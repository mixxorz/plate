#include "surface.hpp"
#include <QCheckBox>
#include <QDialogButtonBox>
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

namespace plate {
namespace {
const QColor green(71, 192, 115), red(235, 80, 80);
QLabel *legend(QString name, QColor color) {
    auto *l = new QLabel;
    l->setText("<span style='color:" + color.name() + "'>●</span> " + name);
    return l;
}
void tally(QAbstractButton *button, bool preview, bool program) {
    auto label = button->text();
    if (preview)
        label += " · Preview";
    if (program)
        label += " · Program";
    button->setAccessibleName(label);
    button->setToolTip(label);
    button->setProperty("preview", preview);
    button->setProperty("program", program);
}
void indicators(QAbstractButton *btn, bool preview, bool program) {
    QPixmap marks(22, 16);
    marks.fill(Qt::transparent);
    QPainter paint(&marks);
    paint.setPen(Qt::NoPen);
    paint.setRenderHint(QPainter::Antialiasing);
    if (preview) {
        paint.setBrush(green);
        paint.drawEllipse(0, 4, 9, 9);
    }
    if (program) {
        paint.setBrush(red);
        paint.drawEllipse(12, 4, 9, 9);
    }
    paint.end();
    btn->setIcon(QIcon(marks));
    btn->setIconSize(marks.size());
}
void icon(QAbstractButton *button, const QImage &image) {
    auto size = button->iconSize();
    QPixmap pix(size);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    QRect frame = pix.rect().adjusted(2, 2, -2, -2);
    if (!image.isNull()) {
        auto scaled = image.size().scaled(frame.size(), Qt::KeepAspectRatio);
        QRect dest(QPoint(), scaled);
        dest.moveCenter(frame.center());
        p.drawImage(dest, image);
    }
    bool preview = button->property("preview").toBool(), program = button->property("program").toBool();
    if (preview || program) {
        p.setPen(QPen(program ? red : green, 2));
        p.drawRect(pix.rect().adjusted(1, 1, 0, 0));
        if (preview && program) {
            p.setClipRect(0, 0, size.width() / 2, size.height());
            p.setPen(QPen(green, 2));
            p.drawRect(pix.rect().adjusted(1, 1, 0, 0));
        }
    }
    p.end();
    button->setIcon(QIcon(pix));
}
QVBoxLayout *content(QScrollArea *scroll) {
    auto *body = new QWidget;
    auto *v = new QVBoxLayout(body);
    v->setSpacing(2);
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
    if (add == "Add Layer") {
        bar->addWidget(legend("Preview", green));
        bar->addWidget(legend("Program", red));
    }
    v->addLayout(bar);
    p.root->resize(add == "Add Layer" ? 460 : 230, 340);
    if (!obs_frontend_add_dock_by_id(id, name, p.root))
        delete p.root;
    return p;
}
Surface::Surface() {
    layers = panel("plate-layers", "Plate Layers", "Add Layer");
    layouts = panel("plate-layouts", "Plate Layouts", "Save Layout");
    if (!layers.root || !layouts.root)
        return;
    layers.add->setObjectName("addLayer");
    layouts.add->setObjectName("saveLayout");
    connect(layers.add, &QPushButton::clicked, this, [this] {
        ask("Layer name", {}, [this](QString n) { stage([&](Stack &s) { s.layers.prepend(Layer{n}); }); });
    });
    connect(layouts.add, &QPushButton::clicked, this, [this] {
        ask("Layout name", {},
            [this](QString n) { stage([&](Stack &s) { s.presets.append(Preset{n, s.memory()}); }); });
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
    unavailable.clear();
    configured = false;
}
void Surface::load(const QByteArray &data) {
    clear();
    mix = std::make_unique<Mixer>();
    if (!data.isEmpty()) {
        if (!mix->state.load(data))
            unavailable = data;
        else
            mix->initialize();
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
    if (mix->sync() || configured != mix->ready())
        draw();
    if (layers.root->isVisible()) {
        if (!monitor) {
            monitor = std::make_unique<Monitor>();
            monitor->update(*mix);
        }
        auto frames = monitor->poll();
        if (!frames.thumbnails.isEmpty()) {
            cache.insert(frames.thumbnails);
            thumbnails();
        }
    } else
        monitor.reset();
}
void Surface::thumbnails() {
    for (auto *btn : layers.scroll->widget()->findChildren<QToolButton *>()) {
        auto key = btn->property("choice").toString();
        if (!key.isEmpty())
            icon(btn, cache.value(key));
    }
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
    auto *rows = content(layers.scroll), *list = content(layouts.scroll);
    const auto &s = mix->state;
    auto r = mix->route;
    bool enabled = configured && r.studio && !r.busy && unavailable.isEmpty();
    layers.add->setEnabled(enabled);
    layouts.add->setEnabled(enabled && !s.layers.isEmpty());
    QString info = message;
    if (!unavailable.isEmpty())
        info = "Unsupported Plate data. Saved configuration preserved.";
    else if (!r.studio)
        info = "Enable Studio Mode to edit Preview.";
    else if (r.busy)
        info = "Waiting for a stable Program.";
    else if (!configured)
        info = "Create two video-only scenes for staging. Keep audio routed independently in OBS.";
    else if (s.layers.isEmpty())
        info = "Add a layer, then click its name to add a source.";
    layers.status->setText(info);
    layers.status->setVisible(!info.isEmpty());
    layouts.status->setText(!configured ? "Set up Plate Layers first."
                            : !r.studio ? "Enable Studio Mode."
                                        : "");
    layouts.status->setVisible(!layouts.status->text().isEmpty());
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
    for (int row = 0; row < s.layers.size(); ++row) {
        auto &l = s.layers.at(row);
        auto id = l.id;
        auto *line = new QHBoxLayout;
        line->setSpacing(3);
        rows->addLayout(line);
        auto *name = new QPushButton;
        name->setText(name->fontMetrics().elidedText(l.name, Qt::ElideRight, 96));
        name->setToolTip(l.name + " · Layer options" + (l.independent ? " · Held across layouts" : ""));
        name->setFixedWidth(116);
        name->setObjectName("layer" + QString::number(row));
        line->addWidget(name);
        connect(name, &QPushButton::clicked, this,
                [=] { layerMenu(id, name->mapToGlobal(name->rect().bottomLeft())); });
        auto selected = [&](const Layout *m, QString key) {
            if (!m)
                return false;
            auto c = m->value(id);
            return key.isEmpty() ? !c.visible : c.visible && c.choice == key;
        };
        auto add = [&](QString key, QString label) {
            auto *btn = new QToolButton;
            btn->setObjectName(QString("shot%1_%2").arg(row).arg(key));
            btn->setText(label);
            btn->setProperty("choice", key);
            tally(btn, selected(preview, key), selected(program, key));
            if (key.isEmpty()) {
                btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
                btn->setFixedWidth(64);
                indicators(btn, selected(preview, key), selected(program, key));
            } else {
                btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
                btn->setIconSize({62, 36});
                btn->setText(btn->fontMetrics().elidedText(" " + label, Qt::ElideRight, 104));
            }
            line->addWidget(btn);
            connect(btn, &QToolButton::clicked, this, [=] {
                editLayer(id, [=](Layer &, Cue &cue) {
                    cue.visible = !key.isEmpty();
                    if (cue.visible)
                        cue.choice = key;
                });
            });
            btn->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(btn, &QWidget::customContextMenuRequested, this,
                    [=](QPoint pt) { layerMenu(id, btn->mapToGlobal(pt)); });
        };
        add({}, "Off");
        for (auto &choice : l.choices) {
            if (choice.source.isEmpty() && !cache.contains(choice.id))
                cache[choice.id] = graphicTile(choice);
            add(choice.id, choice.name);
        }
        line->addStretch();
    }
    layers.scroll->widget()->setEnabled(enabled || !configured);
    thumbnails();
    if (monitor)
        monitor->update(*mix);
    for (int i = 0; i < s.presets.size(); ++i) {
        auto &preset = s.presets.at(i);
        auto matches = [&](const Layout *m) {
            if (!m)
                return false;
            for (auto &l : s.layers)
                if (!l.independent && preset.layout.contains(l.id) &&
                    !(m->value(l.id) == preset.layout.value(l.id)))
                    return false;
            return true;
        };
        auto *btn = new QPushButton(preset.name);
        btn->setObjectName("layout" + QString::number(i));
        btn->setEnabled(enabled);
        tally(btn, matches(preview), matches(program));
        indicators(btn, matches(preview), matches(program));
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
    auto *hold = action("hold", "Hold Across Layouts",
                        [=] { editLayer(id, [](Layer &l, Cue &) { l.independent = !l.independent; }); });
    hold->setCheckable(true);
    hold->setChecked(s.layers.at(i).independent);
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
