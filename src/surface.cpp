#include "surface.hpp"
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QToolButton>
#include <obs-frontend-api.h>
#include <type_traits>

namespace plate {
namespace {
// Paint over the native button so the host keeps its hover, focus and pressed states.
template <class Base> class TallyButton final : public Base {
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
    TallyButton(const QString &name, bool pvw, bool pgm) : preview(pvw), program(pgm) {
        constexpr bool shot = std::is_same_v<Base, QToolButton>;
        QStringList labels{name};
        if (preview)
            labels << (shot ? "Used in Preview" : "Matches Preview");
        if (program)
            labels << (shot ? "Used in Program" : "Matches Program");
        if (shot)
            labels << "Thumbnail shows staged framing";
        auto description = labels.join(" · ");
        this->setAccessibleName(description);
        this->setToolTip(description);
    }
};
void caption(QHBoxLayout *row, const QString &text, int width) {
    auto *name = new QLabel;
    name->setTextFormat(Qt::PlainText);
    name->setAttribute(Qt::WA_TransparentForMouseEvents);
    name->setText(name->fontMetrics().elidedText(text, Qt::ElideRight, width));
    row->addWidget(name, 1);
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
    scroll->setWidget(body);
    QTimer::singleShot(0, body, [=] {
        scroll->verticalScrollBar()->setValue(y);
        scroll->horizontalScrollBar()->setValue(x);
    });
    return v;
}
const Layout *bus(const Stack &s, int id) {
    if (id < 0)
        return nullptr;
    return id == s.live ? &s.program : &s.preview;
}
} // namespace
Surface::Panel Surface::panel(const char *id, const char *name, QString add) {
    Panel p{};
    p.root = new QWidget;
    auto *v = new QVBoxLayout(p.root);
    v->setContentsMargins(4, 0, 4, 4);
    v->setSpacing(4);
    p.scroll = new QScrollArea;
    p.scroll->setWidgetResizable(true);
    v->addWidget(p.scroll);
    p.status = new QLabel;
    p.status->setWordWrap(true);
    v->addWidget(p.status);
    auto *bar = new QHBoxLayout;
    p.add = new QPushButton(add);
    bar->addWidget(p.add);
    bar->addStretch();
    v->addLayout(bar);
    p.root->resize(add == "Add Layer" ? 580 : 220, 400);
    if (!obs_frontend_add_dock_by_id(id, name, p.root))
        delete p.root;
    return p;
}
Surface::Surface() {
    layouts = panel("plate-layouts", "Plate Layouts", "Save Layout");
    layers = panel("plate-layers", "Plate Layers", "Add Layer");
    if (!layers.root || !layouts.root)
        return;
    layers.add->setObjectName("addLayer");
    layouts.add->setObjectName("saveLayout");
    connect(layers.add, &QPushButton::clicked, this, [this] {
        ask("Layer name", {}, [this](QString n) { stage([&](Stack &s) { s.layers.prepend(Layer{n}); }); });
    });
    connect(layouts.add, &QPushButton::clicked, this, [this] {
        ask("Layout name", {}, [this](QString n) {
            stage([&](Stack &s) {
                auto saved = s.memory();
                if (!saved.isEmpty())
                    s.presets.append(Preset{n, saved});
            });
        });
    });
    connect(&timer, &QTimer::timeout, this, &Surface::poll);
    timer.start(125);
}
void Surface::clear() {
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
void Surface::load(const QByteArray &data) {
    clear();
    mix = std::make_unique<Mixer>();
    if (!data.isEmpty()) {
        if (!mix->state.load(data))
            unavailable = data;
        else {
            mix->initialize();
            message = mix->error;
        }
    }
    draw();
}
QByteArray Surface::save() const {
    if (!unavailable.isEmpty())
        return unavailable;
    if (!mix || (mix->state.scenes[0].isEmpty() && mix->state.layers.isEmpty()))
        return {};
    return mix->state.save();
}
void Surface::poll() {
    if (!layers.root || !layouts.root || !mix)
        return;
    if (!layers.root->isVisible() && !layouts.root->isVisible()) {
        monitor.reset();
        return;
    }
    if (mix->sync() || configured != mix->ready() || canvas() != videoSize)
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
    // Match the centered inner/outer OBS bounds on the full canvas. An off
    // choice still shows where it will land if selected in the next draft.
    auto size = videoSize.scaled(tile.picture->size(), Qt::KeepAspectRatio);
    if (size.isEmpty())
        return;
    QPixmap pix(size);
    QPainter p(&pix);
    auto palette = tile.picture->palette();
    auto base = palette.color(QPalette::Base);
    auto alt = palette.color(QPalette::Text);
    alt.setAlpha(16);
    p.fillRect(pix.rect(), base);
    for (int y = 0; y < size.height(); y += 6)
        for (int x = (y / 6 % 2) * 6; x < size.width(); x += 12)
            p.fillRect(x, y, 6, 6, alt);
    auto sample = cache.value(tile.key);
    if (!sample.sourceSize.isEmpty()) {
        auto b = tile.cue.box;
        QRectF bounds(b.x() * size.width() / 100, b.y() * size.height() / 100, b.width() * size.width() / 100,
                      b.height() * size.height() / 100);
        auto mode = tile.cue.fill ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
        QRectF target(QPointF(), QSizeF(sample.sourceSize).scaled(bounds.size(), mode));
        target.moveCenter(bounds.center());
        p.setClipRect(bounds);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target, sample.pixels);
    }
    p.end();
    tile.picture->setPixmap(pix);
}
void Surface::stage(const std::function<void(Stack &)> &edit) {
    if (!mix || !unavailable.isEmpty())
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
void Surface::draw() {
    if (!layers.root || !layouts.root || !mix)
        return;
    configured = mix->ready();
    videoSize = canvas();
    thumbnails.clear();
    auto *rows = content(layers.scroll), *list = content(layouts.scroll);
    const auto &s = mix->state;
    auto r = mix->route;
    bool enabled = configured && r.studio && !r.busy && unavailable.isEmpty();
    layers.add->setEnabled(enabled);
    bool hasLayers = !s.memory().isEmpty();
    layouts.add->setEnabled(enabled && hasLayers);
    QString info = message;
    layers.status->setObjectName("plateStatus");
    layers.status->setTextFormat(Qt::PlainText);
    layouts.status->setTextFormat(Qt::PlainText);
    if (!unavailable.isEmpty())
        info = "Unsupported Plate data. Saved configuration preserved.";
    else if (!mix->warning.isEmpty())
        info = mix->warning;
    else if (!r.studio)
        info = "Enable Studio Mode to edit Preview.";
    else if (r.busy)
        info = "Waiting for a stable Program.";
    else if (!configured)
        info = "Create two video-only scenes for staging. Keep audio routed independently in OBS.";
    else if (s.layers.isEmpty())
        info = "Add a layer, then use its ⋮ menu to add a source.";
    layers.status->setText(info);
    layers.status->setVisible(!info.isEmpty());
    QString hint = mix->warning;
    if (hint.isEmpty()) {
        if (!configured)
            hint = "Set up Plate Layers first.";
        else if (!r.studio)
            hint = "Enable Studio Mode.";
        else if (!hasLayers)
            hint = "In Plate Layers, choose ⋮ → Include in Layouts on at least one layer.";
    }
    layouts.status->setText(hint);
    layouts.status->setVisible(!hint.isEmpty());
    if ((!configured || !hasLayers || s.presets.isEmpty()) && unavailable.isEmpty()) {
        auto *open = new QPushButton("Show Plate Layers");
        list->addWidget(open);
        connect(open, &QPushButton::clicked, this, [this] {
            if (auto *dock = qobject_cast<QDockWidget *>(layers.root->parentWidget())) {
                dock->show();
                dock->raise();
            }
        });
    }
    if (!configured && unavailable.isEmpty()) {
        auto *create = new QPushButton("Create Plate Scenes");
        create->setObjectName("setup");
        create->setEnabled(r.studio && !r.busy);
        rows->addWidget(create);
        connect(create, &QPushButton::clicked, this, [this] {
            if (mix) {
                mix->setup();
                message = mix->error;
                draw();
            }
        });
    }
    auto *preview = bus(s, r.preview), *program = bus(s, r.program);
    const auto &draft = s.fresh ? s.program : s.preview;
    for (int row = 0; row < s.layers.size(); ++row) {
        const auto &l = s.layers.at(row);
        const auto id = l.id;
        const auto cue = draft.value(id);
        auto *line = new QHBoxLayout;
        line->setSpacing(4);
        rows->addLayout(line);
        auto *eye = new QCheckBox;
        eye->setProperty("visibilityCheckBox", true); // OBS 30
        eye->setProperty("class", "checkbox-icon indicator-visibility");
        eye->setObjectName("visibility" + QString::number(row));
        eye->setAccessibleName("Show " + l.name + " in Preview");
        eye->setToolTip(eye->accessibleName());
        eye->setChecked(cue.visible);
        eye->setEnabled(!l.choices.isEmpty());
        line->addWidget(eye);
        connect(eye, &QCheckBox::clicked, this, [=](bool show) {
            editLayer(id, [&](Layer &layer, Cue &next) {
                if (next.choice.isEmpty() && !layer.choices.isEmpty())
                    next.choice = layer.choices.first().id;
                next.visible = show;
            });
        });
        auto *name = new QLabel;
        name->setTextFormat(Qt::PlainText);
        name->setText(name->fontMetrics().elidedText(l.name, Qt::ElideRight, 86));
        name->setFixedWidth(88);
        name->setToolTip(l.name + (l.independent ? " · Independent" : " · Included in layouts"));
        line->addWidget(name);
        auto *options = new QPushButton;
        options->setObjectName("layer" + QString::number(row));
        options->setProperty("themeID", "menuIconSmall"); // OBS 30
        options->setProperty("class", "icon-dots-vert");
        options->setFixedWidth(28);
        options->setAccessibleName(l.name + " options");
        options->setToolTip(options->accessibleName());
        line->addWidget(options);
        connect(options, &QPushButton::clicked, this,
                [=] { layerMenu(id, options->mapToGlobal(options->rect().bottomLeft())); });
        for (const auto &choice : l.choices) {
            QString key = choice.source.isEmpty() ? choice.id : choice.source;
            if (choice.source.isEmpty() && !cache.contains(key)) {
                auto image = graphicTile(choice);
                cache[key] = {image, image.size()};
            }
            auto selected = [&](const Layout *m) {
                if (!m)
                    return false;
                auto c = m->value(id);
                return c.visible && c.choice == choice.id;
            };
            auto *btn = new TallyButton<QToolButton>(choice.name, selected(preview), selected(program));
            btn->setObjectName(QString("shot%1_%2").arg(row).arg(choice.id));

            btn->setAutoRaise(true);
            btn->setFixedSize(208, 62);
            auto *body = new QHBoxLayout(btn);
            body->setContentsMargins(5, 4, 6, 4);
            body->setSpacing(6);
            auto *picture = new QLabel;
            picture->setObjectName("canvas");
            picture->setFixedSize(96, 54);
            picture->setAlignment(Qt::AlignCenter);
            body->addWidget(picture);
            picture->setAttribute(Qt::WA_TransparentForMouseEvents);
            caption(body, choice.name, 95);
            thumbnails.append({key, cue, picture});
            updatePicture(thumbnails.last());
            line->addWidget(btn);
            connect(btn, &QToolButton::clicked, this, [this, id, choiceId = choice.id] {
                editLayer(id, [&](Layer &, Cue &c) {
                    c.choice = choiceId;
                    c.visible = true;
                });
            });
            btn->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(btn, &QWidget::customContextMenuRequested, this,
                    [=](QPoint pt) { layerMenu(id, btn->mapToGlobal(pt)); });
        }
        line->addStretch();
    }
    layers.scroll->widget()->setEnabled(enabled || !configured);
    if (monitor)
        monitor->update(*mix);
    for (int i = 0; i < s.presets.size(); ++i) {
        auto &preset = s.presets.at(i);
        const auto active = s.included(preset.layout);
        auto matches = [&](const Layout *m) {
            if (!m || active.isEmpty())
                return false;
            for (auto it = active.cbegin(); it != active.cend(); ++it)
                if (!(m->value(it.key()) == it.value()))
                    return false;
            return true;
        };
        auto *btn = new TallyButton<QPushButton>(preset.name, matches(preview), matches(program));
        btn->setMinimumHeight(49);
        auto *body = new QHBoxLayout(btn);
        body->setContentsMargins(12, 3, 5, 3);
        btn->setObjectName("layout" + QString::number(i));
        btn->setEnabled(enabled && !active.isEmpty());
        caption(body, preset.name, 164);
        if (active.isEmpty())
            btn->setToolTip("None of this layout’s saved layers are included.");
        list->addWidget(btn);
        connect(btn, &QPushButton::clicked, this,
                [this, m = preset.layout] { stage([&](Stack &s) { s.recall(m); }); });
        btn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(btn, &QWidget::customContextMenuRequested, this,
                [=](QPoint pt) { presetMenu(i, btn->mapToGlobal(pt)); });
    }
}
void Surface::layerMenu(QString id, QPoint point) {
    if (!mix)
        return;
    auto &s = mix->state;
    int i = s.order().indexOf(id);
    if (i < 0)
        return;
    auto *m = new QMenu(layers.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;
    auto action = [&](QString key, QString text, std::function<void()> run) {
        auto *a = m->addAction(text);
        a->setObjectName(key);
        connect(a, &QAction::triggered, this, run);
        return a;
    };
    action("source", "Add Existing Source…", [=] { pickSource(id); });
    action("image", "Import Image…", [=] { pickImage(id); });
    action("title", "New Lower Third…", [=] { title(id); });
    m->addSeparator();
    action("geometry", "Edit Transform…", [=] { geometry(id); });
    auto *include = action("include", "Include in Layouts",
                           [=] { editLayer(id, [](Layer &l, Cue &) { l.independent = !l.independent; }); });
    include->setCheckable(true);
    include->setChecked(!s.layers.at(i).independent);
    m->addSeparator();
    action("rename", "Rename…", [=, name = s.layers.at(i).name] {
        ask("Layer name", name, [=](QString n) { editLayer(id, [&](Layer &l, Cue &) { l.name = n; }); });
    });
    auto move = [=](int by) {
        stage([&](Stack &s) {
            int from = s.order().indexOf(id);
            if (from >= 0 && from + by >= 0 && from + by < s.layers.size())
                s.layers.move(from, from + by);
        });
    };
    action("up", "Move Up", [=] { move(-1); })->setEnabled(i > 0);
    action("down", "Move Down", [=] { move(1); })->setEnabled(i + 1 < s.layers.size());
    action("remove", "Remove Layer", [=] {
        stage([&](Stack &s) { s.erase(id); });
    })->setEnabled(!s.program.value(id).visible);
    m->popup(point);
}
void Surface::presetMenu(int i, QPoint point) {
    auto *m = new QMenu(layouts.root);
    m->setAttribute(Qt::WA_DeleteOnClose);
    editor = m;
    m->addAction("Replace with Draft", this,
                 [=] { stage([&](Stack &s) { s.presets[i].layout = s.memory(); }); });
    m->addAction("Move to Top", this, [=] { stage([&](Stack &s) { s.presets.move(i, 0); }); });
    m->addAction("Remove Layout", this, [=] { stage([&](Stack &s) { s.presets.removeAt(i); }); });
    m->popup(point);
}
void Surface::geometry(QString id) {
    auto &s = mix->state;
    auto cue = (s.fresh ? s.program : s.preview).value(id);
    auto *d = new QDialog(layers.root);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("Edit Transform");
    auto *form = new QFormLayout(d);
    auto *shortcuts = new QHBoxLayout;
    form->addRow(shortcuts);
    auto field = [&](QString name, int min, double value) {
        auto *f = new QDoubleSpinBox;
        f->setRange(min, 100);
        f->setValue(value);
        f->setObjectName(name);
        f->setSuffix("%");
        form->addRow(name, f);
        return f;
    };
    auto *x = field("X", 0, cue.box.x()), *y = field("Y", 0, cue.box.y());
    auto *w = field("Width", 2, cue.box.width()), *h = field("Height", 2, cue.box.height());
    auto *crop = new QCheckBox("Center crop to fill");
    crop->setChecked(cue.fill);
    form->addRow(crop);
    auto shortcut = [=](QString key, QString text, QRectF box, bool fill) {
        auto *btn = new QPushButton(text);
        btn->setObjectName(key);
        shortcuts->addWidget(btn);
        connect(btn, &QPushButton::clicked, d, [=] {
            x->setValue(box.x());
            y->setValue(box.y());
            w->setValue(box.width());
            h->setValue(box.height());
            crop->setChecked(fill);
        });
    };
    double height = qMin(100., 25. * canvas().width() / canvas().height());
    shortcut("full", "Full", {0, 0, 100, 100}, false);
    shortcut("left", "Left 75%", {0, 12.5, 75, 75}, false);
    shortcut("right", "Right Square", {75, (100 - height) / 2, 25, height}, true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, d, [=] {
        double a = qMin(x->value(), 100 - w->value()), b = qMin(y->value(), 100 - h->value());
        editLayer(id, [&](Layer &, Cue &c) {
            c.box = {a, b, w->value(), h->value()};
            c.fill = crop->isChecked();
        });
        d->accept();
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
}
void Surface::addChoice(QString id, Choice c) {
    editLayer(id, [&](Layer &l, Cue &cue) {
        l.choices << c;
        cue.choice = c.id;
        cue.visible = true;
    });
}
void Surface::pickSource(QString id) {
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
        draw();
        return;
    }
    auto *d = new QInputDialog(layers.root);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("Reuse OBS input");
    d->setLabelText("Existing video source (audio stays in OBS)");
    d->setComboBoxItems(names.keys());
    connect(d, &QInputDialog::textValueSelected, this, [this, id, names](QString n) {
        if (names.contains(n))
            addChoice(id, {n, names.value(n)});
    });
    d->open();
}
void Surface::pickImage(QString id) {
    auto *d =
        new QFileDialog(layers.root, "Import still image", {}, "Images (*.png *.jpg *.jpeg *.webp *.bmp)");
    d->setOption(QFileDialog::DontUseNativeDialog);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setFileMode(QFileDialog::ExistingFile);
    connect(d, &QFileDialog::fileSelected, this, [this, id](QString path) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        Choice c{QFileInfo(path).completeBaseName()};
        if (storeGraphic(c, reader.read()))
            addChoice(id, c);
        else {
            message = "Could not read or save image";
            draw();
        }
    });
    d->open();
}
void Surface::title(QString id) {
    auto *d = new QDialog(layers.root);
    editor = d;
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("New lower third");
    auto *form = new QFormLayout(d);
    auto *name = new QLineEdit, *detail = new QLineEdit;
    d->setObjectName("titleEditor");
    name->setObjectName("titleName");
    detail->setObjectName("titleDetail");
    name->setMinimumWidth(280);
    auto &s = mix->state;
    for (auto &l : s.layers)
        if (l.id == id)
            if (auto *c = l.find((s.fresh ? s.program : s.preview).value(id).choice); c && c->title) {
                name->setText(c->name);
                detail->setText(c->subtitle);
            }
    form->addRow("Name", name);
    form->addRow("Detail", detail);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setObjectName("titleSave");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, d, [this, id, d, name, detail] {
        Choice c{name->text().trimmed(), {}, detail->text().trimmed()};
        if (c.name.isEmpty())
            return;
        c.title = true;
        if (storeGraphic(c, nameplate(c)))
            addChoice(id, c);
        else {
            message = "Could not save title";
            draw();
        }
        d->accept();
    });
    d->open();
}
} // namespace plate
