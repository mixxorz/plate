#include "surface.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollBar>
#include <obs-frontend-api.h>

namespace plate {
namespace {
const QColor green("#59e0af"), red("#ff747b");
QLabel *label(QString text, QString role = "caption") {
    auto *l = new QLabel(text);
    l->setTextFormat(Qt::PlainText);
    l->setProperty("role", role);
    return l;
}
QPushButton *button(QString text, QString id, std::function<void()> fn, QString role = "") {
    auto *b = new QPushButton(text);
    b->setObjectName(id);
    b->setProperty("role", role);
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::ClickFocus);
    QObject::connect(b, &QPushButton::clicked, b, [fn] { fn(); });
    return b;
}
template <class T = QHBoxLayout> T *line(QWidget *parent = nullptr, int gap = 8) {
    auto *l = new T;
    if (parent)
        parent->setLayout(l);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(gap);
    return l;
}
QScrollArea *scrollPanel() {
    auto *a = new QScrollArea;
    a->setFrameShape(QFrame::NoFrame);
    a->setWidgetResizable(true);
    a->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    return a;
}
void replace(QScrollArea *area, QWidget *w) {
    int x = area->horizontalScrollBar()->value(), y = area->verticalScrollBar()->value();
    if (auto *old = area->takeWidget()) {
        old->hide();
        old->deleteLater();
    }
    area->setWidget(w);
    area->horizontalScrollBar()->setValue(x);
    area->verticalScrollBar()->setValue(y);
}
QString shortName(QString name, int width) {
    return QFontMetrics(QApplication::font()).elidedText(name, Qt::ElideRight, width);
}
} // namespace

class Screen : public QWidget {
    QPointF start;
    QRectF original;
    bool resizing = false;
    QRectF frame() const {
        QSize size =
            canvas().scaled(QSize(16, 9).scaled(this->size(), Qt::KeepAspectRatio), Qt::KeepAspectRatio);
        return {(width() - size.width()) / 2., (height() - size.height()) / 2., double(size.width()),
                double(size.height())};
    }
    QRectF outline() const {
        auto f = frame();
        return {f.x() + box.x() * f.width() / 100, f.y() + box.y() * f.height() / 100,
                box.width() * f.width() / 100, box.height() * f.height() / 100};
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor("#0a0c10"));
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QSize sz = QSize(16, 9).scaled(size(), Qt::KeepAspectRatio);
        p.drawImage(QRect((width() - sz.width()) / 2, (height() - sz.height()) / 2, sz.width(), sz.height()),
                    image);
        if (adjust) {
            auto r = outline().adjusted(1, 1, -1, -1);
            p.setPen(QPen(green, 2, Qt::DashLine));
            p.drawRect(r);
            p.fillRect(QRectF(r.bottomRight() - QPointF(11, 11), QSizeF(12, 12)), green);
        }
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (!adjust || e->button() != Qt::LeftButton)
            return;
        start = e->position();
        original = box;
        resizing = QLineF(start, outline().bottomRight()).length() < 23;
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (!adjust || !(e->buttons() & Qt::LeftButton))
            return;
        auto d = e->position() - start;
        double x = d.x() * 100 / frame().width(), y = d.y() * 100 / frame().height();
        if (resizing) {
            box.setWidth(qBound(2., original.width() + x, 100. - original.x()));
            box.setHeight(qBound(2., original.height() + y, 100. - original.y()));
        } else {
            box.moveTo(qBound(0., original.x() + x, 100. - box.width()),
                       qBound(0., original.y() + y, 100. - box.height()));
        }
        adjust(box, false);
        update();
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (adjust && e->button() == Qt::LeftButton) {
            auto callback = adjust;
            callback(box, true);
        }
    }

  public:
    QImage image;
    QRectF box;
    std::function<void(QRectF, bool)> adjust;
    Screen() { setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding); }
};

class Shot : public QPushButton {
    bool pv, pg;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(underMouse() ? QColor("#bdc9d7") : pv ? green : pg ? red : QColor("#404653"), 1.5));
        p.setBrush(QColor("#171a20"));
        p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 5, 5);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (!picture.isNull()) {
            auto size = picture.size().scaled(QSize(96, 50), Qt::KeepAspectRatio);
            p.drawImage(QRect(6 + (96 - size.width()) / 2, (height() - size.height()) / 2, size.width(),
                              size.height()),
                        picture);
        } else {
            p.setPen(QColor("#a5adbb"));
            p.drawText(rect().adjusted(0, 11, 0, -15), Qt::AlignCenter,
                       missing        ? "Unavailable"
                       : id.isEmpty() ? "—"
                                      : "…");
        }
        p.setPen(Qt::white);
        int left = id.isEmpty() ? 4 : 107;
        p.drawText(rect().adjusted(left, id.isEmpty() ? 38 : 24, -4, -5), Qt::AlignCenter,
                   fontMetrics().elidedText(text(), Qt::ElideRight, width() - left - 5));
        int x = left + 5;
        auto tally = [&](QColor c, QString t) {
            p.fillRect(x, 8, 31, 16, c);
            QFont f = font();
            f.setPixelSize(10);
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor("#12151b"));
            p.drawText(QRect(x, 8, 31, 16), Qt::AlignCenter, t);
            x += 33;
        };
        if (pv)
            tally(green, "PVW");
        if (pg)
            tally(red, "PGM");
    }

  public:
    QString id;
    QImage picture;
    bool missing = false;
    Shot(QString key, QString name, bool a, bool b) : QPushButton(name), pv(a), pg(b), id(key) {
        setFixedSize(key.isEmpty() ? 82 : 207, 68);
        setCursor(Qt::PointingHandCursor);
        setToolTip(name + "  ·  Stage in Preview");
        setAccessibleName(name + (pv ? " Preview" : "") + (pg ? " Program" : ""));
    }
};

Surface::Surface(Mixer &m, QWidget *owner) : QWidget(owner, Qt::Window), mix(m), s(m.state) {
    setObjectName("plate");
    setWindowTitle("Plate  ·  OBS Studio");
    resize(QSize(1400, 950).boundedTo(screen()->availableGeometry().size() - QSize(36, 70)));
    setMinimumSize(920, 630);
    setStyleSheet(R"(
    QWidget#plate, QScrollArea, QScrollArea > QWidget > QWidget { background:#16191f; }
    QWidget#plate QWidget {font-size:13px; color:#e8ecf1;}
    QWidget#plate QLabel[role=brand] {font-size:22px; font-weight:700; letter-spacing:1px;}
    QWidget#plate QLabel[role=caption] {color:#a9b3c1; font-weight:600; font-size:12px; letter-spacing:1px;}
    QWidget#plate QLabel[role=green] {color:#59e0af; font-weight:700; letter-spacing:1px;}
    QWidget#plate QLabel[role=red] {color:#ff747b; font-weight:700; letter-spacing:1px;}
    QWidget#plate QLabel[role=layer] {font-size:14px;font-weight:600;}
    QWidget#plate QLabel[role=status] {color:#bac4d1;}
    QWidget#plate QPushButton {background:#303640; border:1px solid #414956; padding:7px 12px; border-radius:5px; font-weight:600;}
    QWidget#plate QCheckBox::indicator {width:16px;height:16px;border:1px solid #65707c; background:#16191f;border-radius:4px;}
    QWidget#plate QCheckBox::indicator:checked {background:#59e0af;}
    QWidget#plate QPushButton:hover {background:#424b5a; border-color:#758293;}
    QWidget#plate QPushButton:checked {background:#354d50; border-color:#59e0af; color:#85f3d1;}
    QWidget#plate QPushButton[role=primary] {background:#67e0ba;color:#10191a;border:0;font-size:15px;}
    QWidget#plate QPushButton[role=primary]:hover {background:#90f7d6;}
    QWidget#plate QPushButton[role=cut] {background:#dce3ec;color:#1b2028;border:0;font-size:15px;}
    QWidget#plate QPushButton[role=cut]:hover {background:white;}
    QWidget#plate QPushButton:disabled {background:#252930;color:#7d8691;border:0;}
    QWidget#plate QWidget[role=row] {background:#21252d; border-radius:6px;}
    QWidget#plate QWidget[role=panel] {background:#21252d; border-radius:7px;}
    QWidget#plate QDoubleSpinBox, QWidget#plate QComboBox, QWidget#plate QLineEdit {background:#171b21; padding:5px; border:1px solid #434c58; border-radius:4px;}
    )");
    auto *root = line<QVBoxLayout>(this, 10);
    root->setContentsMargins(18, 14, 18, 14);
    auto *header = line();
    header->addWidget(label("PLATE", "brand"));
    header->addSpacing(18);
    live = button("Live", "live", [this] {
        editing = false;
        redraw();
    });
    build = button("Build", "build", [this] {
        editing = true;
        redraw();
    });
    for (auto *b : {live, build}) {
        b->setCheckable(true);
        b->setMinimumWidth(84);
        header->addWidget(b);
    }
    header->addStretch();
    header->addWidget(output = label("", "status"));
    header->addSpacing(12);
    header->addWidget(button("Back to OBS", "exit", [this] { close(); }));
    root->addLayout(header);
    body = line(nullptr, 14);
    root->addLayout(body, 1);
    auto *left = line<QVBoxLayout>(nullptr, 8);
    body->addLayout(left, 1);
    auto *monitors = line(nullptr, 12);
    auto bus = [&](Screen *&view, QString text, QString role) {
        auto *col = line<QVBoxLayout>(nullptr, 5);
        auto *title = label(text, role);
        (role == "green" ? previewTitle : programTitle) = title;
        col->addWidget(title);
        view = new Screen;
        view->setObjectName(role);
        col->addWidget(view, 1);
        monitors->addLayout(col, 1);
    };
    bus(preview, "●  PREVIEW", "green");
    bus(program, "●  PROGRAM", "red");
    left->addLayout(monitors, 9);
    auto *bar = line();
    bar->addWidget(status = label("", "status"), 1);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bar->addWidget(button("Reset Preview", "reset", [this] {
        s.reset();
        changed();
    }));
    cut = button("Cut", "cut", [this] { switchBus(0); }, "cut");
    fade = button("Fade", "fade", [this] { switchBus(duration); }, "primary");
    auto *speed = new QComboBox;
    speed->setObjectName("speed");
    for (int ms : {200, 400, 600, 1000, 2000})
        speed->addItem(QString::number(ms) + " ms", ms);
    speed->setCurrentIndex(1);
    connect(speed, &QComboBox::currentIndexChanged, this,
            [this, speed] { duration = speed->currentData().toInt(); });
    for (auto *b : {cut, fade}) {
        b->setFixedSize(115, 40);
        bar->addWidget(b);
    }
    bar->addWidget(speed);
    left->addLayout(bar);
    auto *strip = line();
    strip->addWidget(label("LAYOUTS"));
    layouts = scrollPanel();
    layouts->setFixedHeight(51);
    layouts->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    strip->addWidget(layouts, 1);
    store = button("+ Save layout", "saveLayout", [this] {
        ask("Layout name", "", [this](QString n) {
            s.presets.append(Preset{n, s.memory()});
            changed();
        });
    });
    strip->addWidget(store);
    left->addLayout(strip);
    auto *stackHeader = line();
    stackHeader->addWidget(label("LAYERS"));
    stackHeader->addStretch();
    stackHeader->addWidget(label("PVW   Preview", "green"));
    stackHeader->addSpacing(10);
    stackHeader->addWidget(label("PGM   Program", "red"));
    add = button("+ Add layer", "addLayer", [this] {
        ask("Layer name", "", [this](QString n) {
            Layer l{n};
            s.layers.prepend(l);
            selected = l.id;
            changed();
        });
    });
    stackHeader->addWidget(add);
    left->addLayout(stackHeader);
    rows = scrollPanel();
    left->addWidget(rows, 12);
    editing = s.layers.isEmpty();
    if (!editing)
        selected = s.layers.first().id;
    connect(&timer, &QTimer::timeout, this, [this] { updateScreens(); });
    redraw();
}
void Surface::showEvent(QShowEvent *) {
    mix.refresh();
    mix.watch(true);
    monitor = std::make_unique<Monitor>();
    monitor->update(mix);
    timer.start(80);
    updateScreens();
}
void Surface::hideEvent(QHideEvent *) {
    timer.stop();
    monitor.reset();
    mix.watch(false);
}
Layer *Surface::layer() {
    for (auto &l : s.layers)
        if (l.id == selected)
            return &l;
    return nullptr;
}
void Surface::updateScreens() {
    if (!monitor)
        return;
    auto f = monitor->poll();
    if (!f.preview.isNull()) {
        preview->image = f.preview;
        program->image = f.program;
        preview->update();
        program->update();
    }
    cache.insert(f.thumbnails);
    for (auto *shot : shots) {
        if (!f.thumbnails.contains(shot->id))
            continue;
        shot->picture = cache.value(shot->id);
        shot->update();
    }
    bool busy = mix.busy();
    output->setText(outputActive() ? "●   Plate Program active in OBS"
                                   : "Output inactive   ·   Add Plate Program to an OBS scene");
    bool ready = !busy && mix.missing.isEmpty() && mix.output() && !s.layers.isEmpty();
    cut->setEnabled(ready);
    fade->setEnabled(ready);
    QString text = message;
    if (text.isEmpty())
        text = s.preview == s.program && s.order() == s.programOrder ? "Preview matches Program"
                                                                     : "Changes staged in Preview";
    if (busy)
        text = "Fading to Program…";
    if (!mix.missing.isEmpty())
        text = "Missing input   ·   " + mix.missing.join(", ");
    if (!mix.output())
        text = "OBS Fade transition unavailable";
    status->setText(status->fontMetrics().elidedText(text, Qt::ElideRight, qMax(200, status->width() - 8)));
}
void Surface::switchBus(int ms) {
    if (mix.busy())
        return;
    if (!mix.take(ms)) {
        message = "Input unavailable. Check Preview before taking.";
        mix.refresh();
        if (monitor)
            monitor->update(mix);
        return;
    }
    message.clear();
    if (monitor)
        monitor->update(mix);
    obs_frontend_save();
    redraw();
}
void Surface::changed() {
    message.clear();
    mix.refresh();
    if (monitor)
        monitor->update(mix);
    obs_frontend_save();
    redraw();
}
void Surface::redraw() {
    auto matched = [this](const Layout &bus) {
        for (const auto &p : s.presets) {
            bool same = true, any = false;
            for (const auto &l : s.layers) {
                if (l.independent || !p.layout.contains(l.id))
                    continue;
                any = true;
                if (!(bus.value(l.id) == p.layout.value(l.id)))
                    same = false;
            }
            if (any && same)
                return QString("    /    ") + shortName(p.name, 165);
        }
        return QString();
    };
    previewTitle->setText("●  PREVIEW" + matched(s.preview));
    programTitle->setText("●  PROGRAM" + matched(s.program));
    live->setChecked(!editing);
    build->setChecked(editing);
    add->setVisible(editing);
    store->setVisible(editing);
    if (!layer() && !s.layers.isEmpty())
        selected = s.layers.first().id;
    drawLayouts();
    drawLayers();
    inspect();
    updateScreens();
}
void Surface::drawLayers() {
    shots.clear();
    auto *w = new QWidget;
    auto *list = line<QVBoxLayout>(w, 5);
    if (s.layers.isEmpty()) {
        list->addWidget(label("Add a layer in Build, then choose a source, image or title.", "status"));
        list->addWidget(label(
            "To use Plate on air, add Plate Program to a dedicated OBS scene. Keep audio in OBS.", "status"));
    }
    int idx = 0;
    for (auto &l : s.layers) {
        QString key = l.id;
        auto a = s.preview.value(key), b = s.program.value(key);
        auto *row = new QWidget;
        row->setProperty("role", "row");
        auto *h = line(row);
        h->setContentsMargins(10, 5, 10, 5);
        auto *name = line<QVBoxLayout>();
        QString n = shortName(l.name, 126);
        if (editing) {
            auto *select = button(n, "layer" + QString::number(idx), [this, key] {
                selected = key;
                redraw();
            });
            select->setToolTip(l.name);
            select->setCheckable(true);
            select->setChecked(key == selected);
            select->setFixedWidth(152);
            name->addWidget(select);
        } else {
            auto *text = label(n, "layer");
            text->setFixedWidth(152);
            text->setToolTip(l.name);
            name->addWidget(text);
        }
        name->addWidget(
            label(QString("%1   %2").arg(idx + 1, 2, 10, QChar('0')).arg(l.independent ? "HOLD" : "")));
        h->addLayout(name);
        auto tile = [&](QString id, QString title) {
            auto *shot = new Shot(id, title, a.visible ? a.choice == id : id.isEmpty(),
                                  b.visible ? b.choice == id : id.isEmpty());
            shot->setObjectName("shot" + QString::number(idx) + "_" + id);
            shot->setProperty("choice", id);
            shot->missing = !id.isEmpty() && !mix.choices().value(id);
            if (!shot->missing)
                shot->picture = cache.value(id);
            shots << shot;
            connect(shot, &QPushButton::clicked, this, [this, key, id] {
                selected = key;
                auto &cue = s.preview[key];
                cue.visible = !id.isEmpty();
                if (cue.visible)
                    cue.choice = id;
                changed();
            });
            h->addWidget(shot, 0, Qt::AlignVCenter);
        };
        tile({}, "Off");
        for (const auto &choice : l.choices) {
            if (choice.source.isEmpty() && !cache.contains(choice.id) && mix.choices().value(choice.id))
                cache[choice.id] = graphicTile(choice);
            tile(choice.id, choice.name);
        }
        if (l.choices.isEmpty())
            h->addWidget(label(editing ? "Select this layer to add content" : "No choices", "status"));
        h->addStretch();
        if (!editing) {
            auto format = [](Cue c) {
                if (!c.visible)
                    return QString("Off");
                if (c.box == QRectF(0, 0, 100, 100) && !c.fill)
                    return QString("Full frame");
                return QString("%1% × %2%   %3")
                    .arg(qRound(c.box.width()))
                    .arg(qRound(c.box.height()))
                    .arg(c.fill ? "Crop" : "Fit");
            };
            auto *tallies = line<QVBoxLayout>(nullptr, 4);
            for (bool pv : {true, false}) {
                auto *lineItem = line();
                auto *tag = label(pv ? "PVW" : "PGM", pv ? "green" : "red");
                tag->setFixedWidth(44);
                lineItem->addWidget(tag);
                auto *value = label(format(pv ? a : b), "status");
                value->setFixedWidth(145);
                lineItem->addWidget(value);
                tallies->addLayout(lineItem);
            }
            h->addLayout(tallies);
        }
        row->setFixedHeight(78);
        list->addWidget(row);
        ++idx;
    }
    list->addStretch();
    replace(rows, w);
}
void Surface::drawLayouts() {
    auto *w = new QWidget;
    auto *h = line(w);
    int i = 0;
    for (const auto &p : s.presets) {
        auto *b = button(shortName(p.name, 180), "layout" + QString::number(i), [this, i] {
            s.recall(s.presets.at(i).layout);
            changed();
        });
        b->setCheckable(true);
        b->setChecked(p.layout == s.memory());
        b->setToolTip(p.name + "  ·  Recall into Preview");
        h->addWidget(b);
        ++i;
    }
    if (s.presets.isEmpty())
        h->addWidget(label("Save a Preview layout in Build", "status"));
    h->addStretch();
    replace(layouts, w);
}
void Surface::inspect() {
    preview->adjust = {};
    preview->unsetCursor();
    if (inspector) {
        body->removeWidget(inspector);
        inspector->hide();
        inspector->deleteLater();
        inspector = nullptr;
    }
    if (!editing)
        return;
    auto *area = scrollPanel();
    body->addWidget(area);
    inspector = area;
    area->setFixedWidth(326);
    auto *panel = new QWidget;
    panel->setProperty("role", "panel");
    auto *v = line<QVBoxLayout>(panel, 10);
    v->setContentsMargins(14, 14, 14, 14);
    area->setWidget(panel);
    Layer *l = layer();
    if (!l) {
        v->addWidget(label("START A STACK"));
        v->addWidget(button("Add your first layer", "first", [this] { add->click(); }));
        v->addStretch();
        return;
    }
    v->addWidget(label("LAYER   /   " + shortName(l->name, 180)));
    auto *sort = line();
    sort->addWidget(button("Rename", "rename", [this] {
        ask("Layer name", layer()->name, [this](QString n) {
            layer()->name = n;
            changed();
        });
    }));
    int i = s.order().indexOf(selected);
    for (int d : {-1, 1}) {
        auto *move = button(d < 0 ? "Up" : "Down", d < 0 ? "up" : "down", [this, i, d] {
            s.layers.swapItemsAt(i, i + d);
            changed();
        });
        move->setEnabled(i + d >= 0 && i + d < s.layers.size());
        sort->addWidget(move);
    }
    v->addLayout(sort);
    auto *hold = new QCheckBox("Hold through layout changes");
    hold->setChecked(l->independent);
    hold->setObjectName("hold");
    connect(hold, &QCheckBox::toggled, this, [this](bool on) {
        layer()->independent = on;
        changed();
    });
    v->addWidget(hold);
    v->addSpacing(6);
    v->addWidget(label("ADD TO PREVIEW"));
    auto *actions = line(nullptr, 5);
    actions->addWidget(button("Source", "source", [this] { pickSource(); }));
    actions->addWidget(button("Image", "image", [this] { pickImage(); }));
    actions->addWidget(button("Title", "title", [this] { title(); }));
    v->addLayout(actions);
    auto cue = s.preview.value(selected);
    if (const auto *choice = l->find(cue.choice)) {
        if (choice->title)
            v->addWidget(button("Edit title as new choice", "editTitle", [this] { title(); }));
        if (!mix.choices().value(cue.choice))
            v->addWidget(button("Retry missing input", "retry", [this] { changed(); }));
    }
    v->addSpacing(5);
    v->addWidget(label("FRAME   /   % OF CANVAS"));
    auto *grid = new QGridLayout;
    auto r = cue.box;
    const double values[] = {r.x(), r.y(), r.width(), r.height()};
    const QString labels[] = {"X", "Y", "W", "H"};
    for (int n = 0; n < 4; ++n) {
        auto *field = new QDoubleSpinBox;
        field->setObjectName(labels[n]);
        field->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field->setDecimals(2);
        field->setRange(n < 2 ? 0 : 2, n < 2 ? 98 : 100);
        field->setValue(values[n]);
        grid->addWidget(label(labels[n]), n / 2, 2 * (n % 2));
        grid->addWidget(field, n / 2, 2 * (n % 2) + 1);
        connect(field, &QDoubleSpinBox::editingFinished, this, [this, n, field, initial = field->value()] {
            if (field->value() == initial)
                return;
            auto &box = s.preview[selected].box;
            double value = field->value();
            auto old = box;
            if (n == 0)
                box.moveLeft(qMin(value, 100. - box.width()));
            if (n == 1)
                box.moveTop(qMin(value, 100. - box.height()));
            if (n == 2)
                box.setWidth(qMin(value, 100. - box.x()));
            if (n == 3)
                box.setHeight(qMin(value, 100. - box.y()));
            if (box != old)
                changed();
        });
    }
    v->addLayout(grid);
    auto *sizing = line(nullptr, 5);
    for (bool fill : {false, true}) {
        auto *b = button(fill ? "Crop" : "Fit", fill ? "crop" : "fit", [this, fill] {
            s.preview[selected].fill = fill;
            changed();
        });
        b->setCheckable(true);
        b->setChecked(fill == cue.fill);
        sizing->addWidget(b);
    }
    sizing->addWidget(button("Full", "full", [this] {
        s.preview[selected].box = {0, 0, 100, 100};
        changed();
    }));
    v->addLayout(sizing);
    auto *quick = line(nullptr, 5);
    quick->addWidget(button("Left 75%", "left", [this] {
        auto &c = s.preview[selected];
        c.box = {0, 12.5, 75, 75};
        c.fill = false;
        changed();
    }));
    quick->addWidget(button("Right square", "right", [this] {
        double h = qMin(100., 25. * canvas().width() / canvas().height());
        auto &c = s.preview[selected];
        c.box = {75, (100 - h) / 2, 25, h};
        c.fill = true;
        changed();
    }));
    v->addLayout(quick);
    if (cue.visible) {
        preview->box = r;
        preview->setCursor(Qt::SizeAllCursor);
        preview->adjust = [this](QRectF rect, bool done) {
            s.preview[selected].box = rect;
            if (done) {
                changed();
                return;
            }
            mix.moveFrame(selected);
        };
    }
    auto *hint = label("Drag on Preview to move. Drag the lower right corner to resize.", "status");
    hint->setWordWrap(true);
    v->addWidget(hint);
    v->addSpacing(6);
    v->addWidget(label("SAVED LAYOUTS"));
    auto *mem = new QComboBox;
    mem->setMinimumContentsLength(14);
    mem->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (auto &p : s.presets) {
        mem->addItem(p.name);
        if (p.layout == s.memory())
            mem->setCurrentIndex(mem->count() - 1);
    }
    v->addWidget(mem);
    auto *organize = line(nullptr, 5);
    auto *update = button("Replace", "replace", [this, mem] {
        s.presets[mem->currentIndex()].layout = s.memory();
        changed();
    });
    update->setToolTip("Overwrite this layout with Preview");
    auto *move = button("First", "firstLayout", [this, mem] {
        s.presets.move(mem->currentIndex(), 0);
        changed();
    });
    auto *del = button("Delete", "delLayout", [this, mem] {
        s.presets.removeAt(mem->currentIndex());
        changed();
    });
    for (auto *b : {update, move, del}) {
        b->setEnabled(mem->count() > 0);
        organize->addWidget(b);
    }
    v->addLayout(organize);
    v->addStretch();
    auto *remove = button("Remove layer", "remove", [this] {
        s.erase(selected);
        changed();
    });
    remove->setEnabled(!s.program.value(selected).visible);
    remove->setToolTip("Take this layer off Program first");
    v->addWidget(remove);
}
void Surface::ask(QString title, QString value, std::function<void(QString)> done) {
    auto *d = new QInputDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("Plate");
    d->setLabelText(title);
    d->setTextValue(value);
    connect(d, &QInputDialog::textValueSelected, this, [done](QString n) {
        if (!n.trimmed().isEmpty())
            done(n.trimmed());
    });
    d->open();
}
void Surface::addChoice(Choice c) {
    layer()->choices << c;
    auto &cue = s.preview[selected];
    cue.choice = c.id;
    cue.visible = true;
    changed();
}
void Surface::pickSource() {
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
    if (names.isEmpty()) {
        message = "Create an OBS video input in a source scene first.";
        return;
    }
    auto *d = new QInputDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("Reuse OBS input");
    d->setLabelText("Existing video source (audio stays in OBS)");
    d->setComboBoxItems(names.keys());
    connect(d, &QInputDialog::textValueSelected, this, [this, names](QString n) {
        if (names.contains(n))
            addChoice({n, names.value(n)});
    });
    d->open();
}
void Surface::pickImage() {
    auto *d = new QFileDialog(this, "Import still image", {}, "Images (*.png *.jpg *.jpeg *.webp *.bmp)");
    d->setOption(QFileDialog::DontUseNativeDialog);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setFileMode(QFileDialog::ExistingFile);
    connect(d, &QFileDialog::fileSelected, this, [this](QString path) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        Choice c{QFileInfo(path).completeBaseName()};
        if (storeGraphic(c, reader.read()))
            addChoice(c);
        else
            message = "Could not read or save image";
    });
    d->open();
}
void Surface::title() {
    auto *d = new QDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("New lower third");
    auto *form = new QFormLayout(d);
    auto *name = new QLineEdit, *detail = new QLineEdit;
    d->setObjectName("titleEditor");
    name->setObjectName("titleName");
    detail->setObjectName("titleDetail");
    name->setMinimumWidth(280);
    if (auto *c = layer()->find(s.preview.value(selected).choice); c && c->title) {
        name->setText(c->name);
        detail->setText(c->subtitle);
    }
    form->addRow("Name", name);
    form->addRow("Detail", detail);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setObjectName("titleSave");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, d, [this, d, name, detail] {
        Choice c{name->text().trimmed(), {}, detail->text().trimmed()};
        if (c.name.isEmpty())
            return;
        c.title = true;
        if (storeGraphic(c, nameplate(c)))
            addChoice(c);
        else
            message = "Could not save title";
        d->accept();
    });
    d->open();
}
} // namespace plate
