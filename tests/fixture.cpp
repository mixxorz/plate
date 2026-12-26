// CI-only frontend driver. Never installed with the plugin.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QToolButton>
#include <atomic>
#include <cmath>
#include <mutex>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <util/platform.h>

OBS_DECLARE_MODULE()
namespace {
QString dir;
QPointer<QWidget> window;
QDockWidget *layers, *layouts;
std::mutex frameLock;
QImage latest, intermediate;
bool fading = false;
int bestDistance = 256;
std::atomic<int> frames{0}, sound{0}, doubled{0};
QString cameraId, deckId;
void video(void *, video_data *v) {
    QImage image(v->data[0], 320, 180, v->linesize[0], QImage::Format_RGBA8888);
    std::lock_guard guard(frameLock);
    latest = image.copy();
    // Inspect delivered frames rather than guessing presentation time from a GUI timer.
    // The top-left patch goes from dark (A) to pale green (B).
    if (fading) {
        int distance = std::abs(latest.pixelColor(6, 6).green() - 157);
        if (distance < bestDistance) {
            intermediate = latest;
            bestDistance = distance;
        }
    }
    ++frames;
}
QImage sample(QString name) {
    std::lock_guard guard(frameLock);
    latest.save(dir + "/" + name + ".png");
    return latest;
}
void testAudio(void *, size_t, audio_data *audio) {
    auto *p = reinterpret_cast<float *>(audio->data[0]);
    float peak = 0;
    for (uint32_t i = 0; i < audio->frames; ++i)
        peak = qMax(peak, std::abs(p[i]));
    if (peak > 0.04)
        ++sound;
    if (peak > 0.08)
        ++doubled;
}
struct Tone {
    obs_source_t *source;
    uint64_t stamp = 0;
};
void tick(void *data, float) {
    auto &t = *static_cast<Tone *>(data);
    auto now = os_gettime_ns();
    if (!t.stamp || t.stamp + 1000000000 < now)
        t.stamp = now;
    while (t.stamp < now) {
        float pcm[480];
        for (int i = 0; i < 480; ++i)
            pcm[i] = .0625f * std::sin(i * .130899694f);
        obs_source_audio a{};
        a.format = AUDIO_FORMAT_FLOAT_PLANAR;
        a.samples_per_sec = 48000;
        a.speakers = SPEAKERS_STEREO;
        a.frames = 480;
        a.timestamp = t.stamp;
        a.data[0] = a.data[1] = reinterpret_cast<uint8_t *>(pcm);
        obs_source_output_audio(t.source, &a);
        t.stamp += 10000000;
    }
}
void require(bool ok, QString what) {
    if (ok)
        return;
    if (window)
        window->grab().save(dir + "/failure.png");
    blog(LOG_ERROR, "[rehearsal] FAIL: %s", what.toUtf8().constData());
    std::_Exit(17);
}
void artwork() {
    QImage image(1280, 720, QImage::Format_ARGB32_Premultiplied);
    auto save = [&](QString name) { require(image.save(dir + "/" + name + ".png"), "save image"); };
    QLinearGradient g(0, 0, 1280, 720);
    g.setColorAt(0, QColor("#132e44"));
    g.setColorAt(1, QColor("#081623"));
    {
        QPainter p(&image);
        p.fillRect(image.rect(), g);
        p.setPen(QPen(QColor("#265066"), 2));
        for (int i = 0; i < 32; ++i)
            p.drawLine(40 * i, 0, 40 * i + 450, 720);
    }
    save("Midnight");
    if (!QFile::exists(dir + "/camera.png")) {
        image.fill(QColor("#c34832"));
        save("camera");
    }
    {
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(image.rect(), QColor("#dbeade"));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#125f56"));
        p.drawEllipse(780, 48, 630, 630);
        p.setBrush(QColor("#59c6a2"));
        p.drawEllipse(852, 120, 486, 486);
        p.setBrush(QColor("#dbeade"));
        p.drawEllipse(924, 192, 342, 342);
        p.setBrush(QColor("#ff8055"));
        p.drawEllipse(925, 300, 175, 175);
        p.setPen(QColor("#123932"));
        QFont f;
        f.setBold(true);
        f.setPixelSize(26);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 4);
        p.setFont(f);
        p.drawText(88, 100, "FIELDNOTES    /    04");
        f.setLetterSpacing(QFont::AbsoluteSpacing, -3);
        f.setPixelSize(102);
        p.setFont(f);
        p.drawText(82, 318, "Designing");
        p.drawText(82, 427, "for change");
        f.setPixelSize(30);
        f.setBold(false);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        p.setFont(f);
        p.drawText(88, 519, "A systems approach to public space");
    }
    save("slides");
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        p.fillRect(0, 0, 400, 120, QColor("#16edd0"));
    }
    save("banner");
    image.fill(Qt::transparent);
    {
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#102725"));
        p.drawRoundedRect(1112, 36, 128, 52, 8, 8);
        p.setBrush(QColor("#62deba"));
        p.drawEllipse(1127, 52, 20, 20);
        QFont f;
        f.setBold(true);
        f.setPixelSize(22);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(1159, 70, "Field");
    }
    save("Field");
}
void setup() {
    artwork();
    OBSSourceAutoRelease main = obs_frontend_get_current_scene();
    auto scene = obs_scene_from_source(main);
    require(scene, "normal OBS scene");
    OBSSceneAutoRelease bank = obs_scene_create("Inputs");
    auto input = [&](const char *name, QString file) {
        OBSDataAutoRelease settings = obs_data_create();
        obs_data_set_string(settings, "file", (dir + "/" + file + ".png").toUtf8());
        OBSSourceAutoRelease src = obs_source_create("image_source", name, settings, nullptr);
        require(src && obs_scene_add(bank, src), name);
        return QString::fromUtf8(obs_source_get_uuid(src));
    };
    cameraId = input("Main camera", "camera");
    deckId = input("Presentation", "slides");

    OBSSourceAutoRelease audio = obs_source_create("plate_signal", "House audio", nullptr, nullptr);
    require(audio, "independent audio");
    obs_set_output_source(1, audio);
}
void showDocks() {
    auto *obs = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    window = obs;
    auto *menu = obs->findChild<QMenu *>("menuDocks");
    require(menu, "Docks menu");
    auto open = [&](QString id) {
        auto *dock = obs->findChild<QDockWidget *>(id);
        require(dock && menu->actions().contains(dock->toggleViewAction()), "native Docks action " + id);
        if (!dock->isVisible())
            dock->toggleViewAction()->trigger();
        require(dock->isVisible(), "dock opens");
        return dock;
    };
    layers = open("plate-layers");
    layouts = open("plate-layouts");
    // Test-only arrangement, just as an operator drags docks into place.
    obs->showNormal();
#ifdef __linux__
    obs->setGeometry(0, 0, 1440, 900);
#else
    obs->resize(1120, 750);
#endif
    for (auto *d : {layouts, layers}) {
        d->setFloating(false);
        obs->addDockWidget(Qt::BottomDockWidgetArea, d);
    }
    auto *scenes = obs->findChild<QDockWidget *>("scenesDock");
    auto *sources = obs->findChild<QDockWidget *>("sourcesDock");
    auto *mixer = obs->findChild<QDockWidget *>("mixerDock");
    auto *transitions = obs->findChild<QDockWidget *>("transitionsDock");
    if (scenes && sources && mixer && transitions) {
        obs->tabifyDockWidget(scenes, sources);
        obs->tabifyDockWidget(scenes, transitions);
        scenes->raise();
        obs->splitDockWidget(mixer, layouts, Qt::Horizontal);
        obs->splitDockWidget(layouts, layers, Qt::Horizontal);
        obs->resizeDocks({scenes, mixer, layers, layouts}, {175, 200, 585, 175}, Qt::Horizontal);
        obs->resizeDocks({layers}, {405}, Qt::Vertical);
    }
}
void screenshot(QString name) {
#ifdef __linux__
    auto *screen = window->screen();
    require(screen->grabWindow(0, 0, 0, window->width(), window->height()).save(dir + "/" + name + ".png"),
            "OBS screenshot");
#else
    Q_UNUSED(name);
#endif
}
QPushButton *transition() {
    for (auto *b : window->findChildren<QPushButton *>())
        if (b->isVisible() && b->text() == "Transition")
            return b;
    require(false, "native Transition button");
    return nullptr;
}
void take(bool fade = false) {
    obs_frontend_source_list list{};
    obs_frontend_get_transitions(&list);
    bool found = false;
    for (size_t i = 0; i < list.sources.num; ++i) {
        auto *src = list.sources.array[i];
        if (qstrcmp(obs_source_get_unversioned_id(src), fade ? "fade_transition" : "cut_transition") == 0) {
            obs_frontend_set_current_transition(src);
            found = true;
            break;
        }
    }
    obs_frontend_source_list_free(&list);
    if (fade)
        obs_frontend_set_transition_duration(2000);
    auto *button = transition();
    require(found && button->isEnabled(), "ready for native transition");
    button->click();
}
template <class T> T *widget(QString name) {
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();
    for (auto *w : window->findChildren<T *>(name))
        if (w->isVisible())
            return w;
    require(false, "missing widget " + name);
    return nullptr;
}
void click(QString id) {
    auto *b = widget<QAbstractButton>(id);
    require(b->isEnabled(), "disabled " + id);
    b->click();
}
QToolButton *tile(int row, QString text) {
    QApplication::processEvents();
    for (auto *b : window->findChildren<QToolButton *>())
        if (b->isVisible() && b->objectName().startsWith("shot" + QString::number(row) + "_") &&
            b->accessibleName().startsWith(text))
            return b;
    require(false, "missing tile " + text);
    return nullptr;
}
template <class T> T *dialog() {
    const auto dialogs = window->findChildren<T *>();
    for (auto it = dialogs.crbegin(); it != dialogs.crend(); ++it)
        if ((*it)->isVisible())
            return *it;
    require(false, "dialog");
    return nullptr;
}
void action(int row, QString key) {
    click("layer" + QString::number(row));
    auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    require(m, "layer context menu");
    auto *a = m->findChild<QAction *>(key);
    require(a && a->isEnabled(), "menu action " + key);
    m->hide();
    a->trigger();
}
void frame(int row, QString key) {
    action(row, "geometry");
    click(key);
    dialog<QDialog>()->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
}
void enter(QString id, QString name) {
    if (id == "source")
        action(0, id);
    else
        click(id);
    auto *d = dialog<QInputDialog>();
    d->setTextValue(name);
    static_cast<QDialog *>(d)->accept();
}
void image(QString name) {
    action(0, "image");
    auto *d = dialog<QFileDialog>();
    d->setDirectory(dir);
    auto *filename = d->findChild<QLineEdit *>("fileNameEdit");
    require(filename, "file name field");
    filename->setText(name + ".png");
    static_cast<QDialog *>(d)->accept();
    require(tile(0, name), "image imported");
}
void title(QString name, QString detail, int row = 0) {
    action(row, "title");
    auto *d = widget<QDialog>("titleEditor");
    auto *primary = d->findChild<QLineEdit *>("titleName");
    auto *secondary = d->findChild<QLineEdit *>("titleDetail");
    auto *save = d->findChild<QPushButton *>("titleSave");
    require(primary && secondary && save, "title editor fields");
    primary->setText(name);
    secondary->setText(detail);
    save->click();
}
int delta(QImage a, QImage b, QRect r = QRect(0, 0, 320, 180)) {
    int total = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            auto u = a.pixelColor(x, y), v = b.pixelColor(x, y);
            total += qAbs(u.red() - v.red()) + qAbs(u.green() - v.green()) + qAbs(u.blue() - v.blue());
        }
    return total / r.width() / r.height();
}
QImage a, b, cameraTile, slideTile;
QImage canvasTile(int row, QString name) {
    auto *label = tile(row, name)->findChild<QLabel *>("canvas");
    require(label && !label->pixmap().isNull(), "shot canvas " + name);
    auto frame = label->pixmap().toImage();
    require(frame.width() * 9 == frame.height() * 16, "full canvas aspect");
    return frame.scaled(320, 180, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}
QColor outline(QAbstractButton *button) {
    auto image = button->grab().toImage();
    return image.pixelColor(image.width() / 2, 1);
}
void checkMatches() {
    click("layout0");
    // Camera and Camera + slides now agree on every included layer.
    action(2, "include");
    for (auto key : {"layout0", "layout1"}) {
        auto *button = widget<QPushButton>(key);
        require(button->toolTip().contains("Matches Preview") &&
                    button->accessibleName().contains("Matches Program"),
                "all matching layouts report both buses");
    }
    action(2, "include");
    require(!widget<QPushButton>("layout1")->accessibleName().contains("Matches"),
            "re-included slides distinguish layouts");
}
void checkTiles() {
    auto *camera = tile(3, "Main camera");
    require(camera->accessibleName().contains("Used in Preview") &&
                camera->toolTip().contains("Used in Program") && camera->toolTip().contains("staged framing"),
            "full Program and square Preview share camera");
    auto red = outline(camera), green = outline(tile(2, "Presentation"));
    require(red.red() > red.green() + 80 && green.green() > green.red() + 70 &&
                red == outline(widget<QPushButton>("layout0")) &&
                green == outline(widget<QPushButton>("layout3")) &&
                red != outline(widget<QPushButton>("layout1")) &&
                green != outline(widget<QPushButton>("layout1")),
            "Program takes precedence and both docks use the same outline colors");
    cameraTile = canvasTile(3, "Main camera");
    slideTile = canvasTile(2, "Presentation");
    auto title = canvasTile(1, "Maya Chen");
    auto logo = canvasTile(0, "Field");
    // Transparent space shares the same checkerboard at the same canvas coordinates.
    require(delta(cameraTile, title, {0, 0, 230, 130}) == 0 &&
                delta(cameraTile, title, {18, 144, 67, 16}) > 18,
            "lower third occupies only the bottom of the canvas");
    require(delta(cameraTile, logo, {278, 9, 29, 11}) > 16 && delta(cameraTile, logo, {252, 27, 65, 15}) == 0,
            "logo in upper right");
    require(delta(cameraTile, slideTile, {20, 4, 180, 13}) == 0 &&
                delta(cameraTile, slideTile, {10, 40, 100, 70}) > 150,
            "slides fitted on left with margin");
    require(delta(cameraTile, title, {244, 57, 70, 64}) > 40, "camera on right");
}

int before;
void finish() {
    OBSSourceAutoRelease audio = obs_get_source_by_name("House audio");
    require(audio && obs_source_active(audio) && !obs_source_muted(audio) && sound > 4 && !doubled,
            "audio level");
    require(!obs_frontend_streaming_active() && !obs_frontend_recording_active(), "outputs idle");
    obs_remove_raw_video_callback(video, nullptr);
    obs_remove_raw_audio_callback(0, testAudio, nullptr);
    blog(LOG_INFO, "[rehearsal] PASS frames=%d audio=%d overlevel=%d fps=%.1f render=%.2fms", frames.load(),
         sound.load(), doubled.load(), obs_get_active_fps(), obs_get_average_frame_time_ns() / 1e6);
    audio = nullptr;
    static_cast<QWidget *>(obs_frontend_get_main_window())->close();
}
void feed(const char *name) {
    OBSSourceAutoRelease src = obs_get_source_by_uuid(deckId.toUtf8());
    require(src, "shared presentation source");
    OBSDataAutoRelease settings = obs_data_create();
    obs_data_set_string(settings, "file", (dir + "/" + name + ".png").toUtf8());
    // Simulates an external feed changing content, never a Plate action.
    obs_source_update(src, settings);
}
void verifyC() {
    auto c = sample("split");
    require(delta(b, c) > 35, "C must actually air on fresh Cut");
    require(delta(cameraTile, c, {245, 55, 70, 70}) < 70 && delta(slideTile, c, {5, 28, 228, 105}) < 45,
            "staged camera crop and slide framing match delivered C pixels");
    int accent = 0;
    for (int x = 14; x <= 19; ++x)
        for (int y = 144; y <= 161; ++y) {
            auto color = c.pixelColor(x, y);
            if (color.green() > 130 && color.green() - color.red() > 45)
                ++accent;
        }
    require(delta(a, c, {280, 11, 25, 9}) < 16 && delta(a, c, {20, 145, 60, 16}) < 95 && accent > 8,
            "logo and title held");
    OBSSourceAutoRelease camera = obs_get_source_by_uuid(cameraId.toUtf8());
    OBSSourceAutoRelease slides = obs_get_source_by_uuid(deckId.toUtf8());
    require(camera && slides && obs_source_showing(camera) && obs_source_showing(slides),
            "shared input identity");
    require(sound > before + 30, "audio continues during transition");
    feed("banner");
    QTimer::singleShot(1250, [] {
        click("layout1");
        take();
        QTimer::singleShot(1250, [] {
            auto overlay = sample("overlay");
            require(overlay.pixelColor(6, 6).green() > 190 && delta(a, overlay, {10, 42, 300, 130}) < 4,
                    "alpha over camera");
            feed("slides");
            QTimer::singleShot(1250, [] {
                require(delta(b, sample("external")) < 4, "external feed stays live");
                click("layout3");
                take();
                layers->close();
                layouts->close();
                obs_frontend_save();
                QTimer::singleShot(600, finish);
            });
        });
    });
}
void settle() {
    {
        std::lock_guard guard(frameLock);
        fading = false;
    }
    b = sample("B");
    require(!intermediate.isNull() && delta(intermediate, a) > 10 && delta(intermediate, b) > 10 &&
                bestDistance < 54,
            QString("intermediate fade frame, closest green distance %1, frames %2")
                .arg(bestDistance)
                .arg(frames.load()));
    intermediate.save(dir + "/during.png");
    require(b.pixelColor(6, 6).green() > 185 && delta(a, b) > 70, "B pixels");
    require(tile(2, "Presentation")->accessibleName().contains("Program") &&
                !tile(3, "Main camera")->accessibleName().contains("Program"),
            "B tally");

    layers->close();
    layouts->close();
    obs_frontend_set_preview_program_mode(false);
    QTimer::singleShot(1100, [] {
        require(!layers->isVisible() && !layouts->isVisible() && delta(b, sample("closed")) < 3,
                "B survives dock and Studio Mode exit");
        showDocks();
        QTimer::singleShot(450, [] {
            require(!widget<QPushButton>("layout3")->isEnabled(), "no staging in normal mode");
            obs_frontend_set_preview_program_mode(true);
            QTimer::singleShot(700, [] {
                click("layout3");
                QTimer::singleShot(650, [] {
                    require(delta(b, sample("C-preview")) < 3, "C stays in Preview");
                    take();
                    QTimer::singleShot(1550, verifyC);
                });
            });
        });
    });
}
void fade() {
    require(delta(a, sample("staged")) < 3, "edits leaked to Program");
    tile(1, "Maya Chen")->click();
    tile(0, "Field")->click();
    click("layout2");
    before = sound;
    {
        std::lock_guard guard(frameLock);
        fading = true;
    }
    take(true);
    QTimer::singleShot(650, [] {
        auto *c = widget<QPushButton>("layout3");
        require(!c->isEnabled() && !transition()->isEnabled(), "busy gate");
        c->click();
        QMetaObject::invokeMethod(c, "clicked", Qt::DirectConnection, Q_ARG(bool, false));
        transition()->click();
        bool cut = false;
        for (auto *b : window->findChildren<QPushButton *>())
            if (b->isVisible() && b->text() == "Cut") {
                cut = true;
                require(!b->isEnabled(), "native Cut locked");
                b->click();
            }
        require(cut, "native Quick Transition Cut");
    });
    QTimer::singleShot(3900, settle);
}
void live() {
    require(frames > 3, "raw output");
    a = sample("A");
    require(a.pixelColor(6, 6).green() < 165, "A camera pixel");
    checkMatches();
    click("layout3");
    QTimer::singleShot(1200, [] {
        require(delta(a, sample("split-preview")) < 3, "split stays off air");
        checkTiles();
        screenshot("Plate-Compact");
#ifdef __linux__
        window->resize(1840, 1000);
        auto *obs = static_cast<QMainWindow *>(obs_frontend_get_main_window());
        auto *scenes = obs->findChild<QDockWidget *>("scenesDock");
        auto *sources = obs->findChild<QDockWidget *>("sourcesDock");
        auto *mixer = obs->findChild<QDockWidget *>("mixerDock");
        auto *transitions = obs->findChild<QDockWidget *>("transitionsDock");
        if (scenes && sources && mixer && transitions) {
            obs->splitDockWidget(scenes, sources, Qt::Horizontal);
            obs->splitDockWidget(layers, transitions, Qt::Horizontal);
            obs->resizeDocks({scenes, sources, mixer, layers, layouts, transitions},
                             {175, 190, 230, 550, 170, 205}, Qt::Horizontal);
        }
#endif
        QTimer::singleShot(700, [] {
            screenshot("Plate-Docks");
#ifdef __linux__
            click("layer1");
#endif
            QTimer::singleShot(350, [] {
#ifdef __linux__
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                require(menu && !menu->findChild<QAction *>("include")->isChecked(),
                        "title independent by default");
                screenshot("Plate-Layer-Menu");
                menu->close();
#endif
                frame(3, "full");
                require(delta(canvasTile(3, "Main camera"), a, {12, 16, 240, 116}) < 52,
                        "full transform immediately updates the camera tile");
                title("Ari Vega", "Product strategist", 1);
                image("Midnight");
                QTimer::singleShot(650, fade);
            });
        });
    });
}
void arrange() {
    click("setup");
    enter("addLayer", "Background");
    image("Midnight");
    require(!widget<QPushButton>("saveLayout")->isEnabled(), "new layers start independent");
    action(0, "include");
    enter("addLayer", "Camera");
    enter("source", "Main camera");
    action(0, "include");
    enter("addLayer", "Slides");
    enter("source", "Presentation");
    action(0, "include");
    click("visibility0");
    enter("saveLayout", "Camera");
    tile(0, "Presentation")->click();
    enter("saveLayout", "Camera + slides");
    click("visibility1");
    enter("saveLayout", "Slides");
    tile(1, "Main camera")->click();
    frame(1, "right");
    frame(0, "left");
    enter("saveLayout", "Split screen");
    for (int row = 0; row < 3; ++row)
        action(row, "include");
    auto *empty = widget<QPushButton>("layout3");
    require(!empty->isEnabled() && empty->accessibleName() == "Split screen" &&
                !widget<QPushButton>("saveLayout")->isEnabled(),
            "no empty layout recall, tally or save");
    for (int row = 0; row < 3; ++row)
        action(row, "include");
    click("layout0");
    enter("addLayer", "Lower thirds");
    title("Jonas Ellis", "Design researcher");
    title("Maya Chen", "Creative director");
    enter("addLayer", "Brand");
    image("Field");

    QTimer::singleShot(900, [] {
        require(sample("before").pixelColor(6, 6).green() < 10, "setup leaves original scene live");
        take();
        QTimer::singleShot(1700, live);
    });
}
void switchCollections() {
    obs_frontend_set_current_scene_collection("Spare");
    QTimer::singleShot(1300, [] {
        showDocks();
        QTimer::singleShot(500, [] {
            require(widget<QPushButton>("setup"), "separate collection starts empty");
            obs_frontend_set_current_scene_collection("Rehearsal");
            QTimer::singleShot(1900, [] {
                require(delta(sample("returned"), QImage(dir + "/A.png")) < 4, "collection round trip");
                finish();
            });
        });
    });
}
#ifdef __linux__
// The three launches have independent OBS homes. The collection is copied
// verbatim, first alone and then alongside its two immutable PNG files.
void portable(QString mode) {
    showDocks();
    obs_frontend_set_preview_program_mode(true);
    auto capture = [mode] {
        auto *status = layers->findChild<QLabel *>("plateStatus");
        bool missing = mode == "missing";
        require(status && status->text().contains("Missing graphics") == missing, "cold load graphic status");
        if (missing)
            require(status->isVisible() && status->text().contains("Maya Chen") &&
                        status->text().contains("slides"),
                    "visible missing title and still warning");
        auto program = sample(mode + "-program");
        auto preview = window->screen()->grabWindow(0, 20, 100, 540, 286).toImage().scaled(320, 180);
        preview.save(dir + "/" + mode + "-preview.png");
        if (mode == "prepare") {
            require(program.pixelColor(10, 10).green() > 180 && delta(program, preview) > 45,
                    "distinct original shots");
        } else if (missing) {
            require(program.pixelColor(10, 10).green() < 10, "missing content absent from actual output");
            screenshot("Missing-Graphics");
        } else {
            require(delta(program, QImage(dir + "/prepare-program.png")) < 3 &&
                        delta(preview, QImage(dir + "/prepare-preview.png")) < 3,
                    "restored Program and native Preview pixels");
        }
        obs_remove_raw_video_callback(video, nullptr);
        blog(LOG_INFO, "[rehearsal] PASS portable %s", mode.toUtf8().constData());
        window->close();
    };
    if (mode != "prepare") {
        QTimer::singleShot(1500, capture);
        return;
    }
    artwork();
    QTimer::singleShot(800, [capture] {
        click("setup");
        enter("addLayer", "Still");
        image("slides");
        enter("addLayer", "Title");
        title("Maya Chen", "Creative director");
        QTimer::singleShot(800, [capture] {
            take();
            QTimer::singleShot(1100, [capture] {
                frame(1, "right");
                QTimer::singleShot(1000, capture);
            });
        });
    });
}
#endif
void start() {
    video_scale_info vi{VIDEO_FORMAT_RGBA, 320, 180, VIDEO_RANGE_FULL, VIDEO_CS_709};
    obs_add_raw_video_callback(&vi, video, nullptr);
#ifdef __linux__
    if (qEnvironmentVariableIsSet("PLATE_PORTABLE")) {
        portable(qEnvironmentVariable("PLATE_PORTABLE"));
        return;
    }
#endif
    audio_convert_info ai{48000, AUDIO_FORMAT_FLOAT_PLANAR, SPEAKERS_STEREO};
    obs_add_raw_audio_callback(0, &ai, testAudio, nullptr);
    if (qEnvironmentVariableIsSet("PLATE_RESTART")) {
        showDocks();
        QTimer::singleShot(1600, [] {
            require(delta(sample("restart"), QImage(dir + "/split.png")) < 4, "Program restored");
            require(tile(3, "Main camera")->accessibleName().contains("Program"), "tally restored");
            click("layout0");
            take();
            layers->close();
            layouts->close();
            QTimer::singleShot(1400, [] {
                require(delta(sample("recalled"), QImage(dir + "/A.png")) < 4, "camera recalled");

                obs_frontend_set_preview_program_mode(false);
                OBSSourceAutoRelease bank = obs_get_source_by_name("Rehearsal");
                obs_frontend_set_current_scene(bank);
                QTimer::singleShot(1000, [] {
                    require(sample("fallback").pixelColor(6, 6).green() < 10, "normal scene output");
                    OBSSourceAutoRelease main = obs_get_source_by_name("Plate B");
                    require(main, "Plate B scene");
                    obs_frontend_set_current_scene(main);
                    QTimer::singleShot(1100, switchCollections);
                });
            });
        });
    } else {
        setup();
        QTimer::singleShot(650, [] {
            showDocks();
            obs_frontend_set_preview_program_mode(true);
            QTimer::singleShot(750, arrange);
        });
    }
}
void event(obs_frontend_event e, void *) {
    if (e == OBS_FRONTEND_EVENT_FINISHED_LOADING)
        QTimer::singleShot(750, start);
}
} // namespace
bool obs_module_load() {
    dir = qEnvironmentVariable("PLATE_REHEARSAL");
    if (dir.isEmpty())
        return false;
    obs_source_info info{};
    info.id = "plate_signal";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.get_name = [](void *) { return "Rehearsal tone"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return new Tone{s}; };
    info.destroy = [](void *d) { delete static_cast<Tone *>(d); };
    info.video_tick = tick;
    obs_register_source(&info);
    obs_frontend_add_event_callback(event, nullptr);
    return true;
}
