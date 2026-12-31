// CI-only frontend driver. Never installed with the plugin.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QThread>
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
QImage latest, intermediate, reference;
int mismatch = 0;
bool fading = false;
int bestDistance = 256;
std::atomic<int> frames{0}, sound{0}, doubled{0};
QString cameraId, deckId;
bool sampleRamp = false, strayFrame = false;
QList<int> ramp;
bool watchInterruption = false;
int obsoleteFrames = 0, enteringBlue = 0, leavingBlue = 0;
void video(void *, video_data *v) {
    QImage image(v->data[0], 320, 180, v->linesize[0], QImage::Format_RGBA8888);
    std::lock_guard guard(frameLock);
    latest = image.copy();
    if (watchInterruption) {
        auto c = image.pixelColor(160, 90);
        if ((c.red() > 12 && c.green() > 12) || qMax(c.red(), qMax(c.green(), c.blue())) < 85)
            ++obsoleteFrames;
        if (c.blue() > 12 && c.red() > 12)
            ++enteringBlue;
        if (c.blue() > 12 && c.green() > 12)
            ++leavingBlue;
    }
    if (sampleRamp) {
        auto pixel = image.pixelColor(160, 90);
        strayFrame |= pixel.green() > 12 || pixel.red() + pixel.blue() < 210;
        ramp << pixel.red() - pixel.blue();
    }
    if (!reference.isNull() && reference != latest)
        ++mismatch;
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
std::atomic<int> mediaBlocks{0}, mediaLeak{0}, nativeBlocks{0};
std::atomic<bool> expectMovie{false};
void embedded(void *, obs_source_t *, const audio_data *a, bool) {
    auto *p = reinterpret_cast<float *>(a->data[1]);
    if (!p)
        return;
    for (uint32_t i = 0; i < a->frames; ++i)
        if (std::abs(p[i]) > .04) {
            ++mediaBlocks;
            break;
        }
}
std::atomic<float> rightPeak{0};
void testAudio(void *, size_t, audio_data *audio) {
    auto *p = reinterpret_cast<float *>(audio->data[0]);
    float peak = 0;
    for (uint32_t i = 0; i < audio->frames; ++i)
        peak = qMax(peak, std::abs(p[i]));
    auto *r = reinterpret_cast<float *>(audio->data[1]);
    float right = 0;
    for (uint32_t i = 0; i < audio->frames; ++i)
        right = qMax(right, std::abs(r[i]));
    if (right > rightPeak)
        rightPeak = right;
    if (expectMovie) {
        if (right > .04)
            ++nativeBlocks;
        if (right > .08)
            ++doubled;
    } else if (right > .001)
        ++mediaLeak;
    if (peak > 0.04)
        ++sound;
    if (peak > 0.08)
        ++doubled;
}
std::atomic_bool quietMic{false};
struct Tone {
    obs_source_t *source;
    uint64_t stamp = 0;
};
void tick(void *data, float) {
    auto &t = *static_cast<Tone *>(data);
    auto now = os_gettime_ns();
    if (!t.stamp || t.stamp + 1000000000 < now)
        t.stamp = now;
    // Simulate a slow video-driven input. Its muted pre-fader signal
    // should stay gray between batches, while the actual mix stays silent.
    if (obs_source_muted(t.source) && now < t.stamp + 150000000)
        return;
    while (t.stamp < now) {
        float pcm[480];
        // Constant mic samples make the two independent inputs additive
        // regardless of the audio block offsets on different machines.
        if (!qstrcmp(obs_source_get_unversioned_id(t.source), "plate_mic"))
            std::fill_n(pcm, 480, quietMic ? 0.f : .0625f);
        else
            for (int i = 0; i < 480; ++i)
                pcm[i] = .0625f * std::sin(i * .130899694f);
        obs_source_audio a{};
        a.format = AUDIO_FORMAT_FLOAT_PLANAR;
        a.samples_per_sec = 48000;
        a.speakers = SPEAKERS_STEREO;
        a.frames = 480;
        a.timestamp = t.stamp;
        float silent[480] = {};
        a.data[1] = reinterpret_cast<uint8_t *>(silent);
        a.data[0] = reinterpret_cast<uint8_t *>(pcm);
        if (qstrcmp(obs_source_get_unversioned_id(t.source), "plate_signal"))
            std::swap(a.data[0], a.data[1]);
        obs_source_output_audio(t.source, &a);
        t.stamp += 10000000;
    }
}
void require(bool ok, QString what) {
    if (ok)
        return;
    if (window)
        window->screen()->grabWindow(0).save(dir + "/failure.png");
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
    for (QString name : {"Maya Chen", "Jonas Ellis", "Ari Vega"}) {
        image.fill(Qt::transparent);
        QPainter p(&image);
        p.fillRect(64, 562, 320, 98, QColor(14, 22, 33, 242));
        p.fillRect(64, 562, 7, 98, QColor("#65e6cb"));
        QFont f;
        f.setPixelSize(32);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(94, 622, name);
        p.end();
        save(name);
    }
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
#ifdef __linux__
    OBSDataAutoRelease opt = obs_data_create();
    obs_data_set_string(opt, "local_file", (dir + "/camera.mkv").toUtf8());
    obs_data_set_bool(opt, "looping", true);
    obs_data_set_bool(opt, "restart_on_activate", false);
    obs_data_set_bool(opt, "close_when_inactive", false);
    OBSSourceAutoRelease media = obs_source_create("ffmpeg_source", "Main camera", opt, nullptr);
    require(media && obs_scene_add(bank, media), "audio-bearing media");
    // Route this device to track 2 as an operator might. Track 1 must
    // stay clean while the dedicated audio rehearsal tests native inclusion.
    obs_source_set_audio_mixers(media, 2);
    cameraId = obs_source_get_uuid(media);
    obs_source_add_audio_capture_callback(media, embedded, nullptr);
#else
    cameraId = input("Main camera", "camera");
#endif
    deckId = input("Presentation", "slides");
    for (auto name : {"Midnight", "Field", "Jonas Ellis", "Maya Chen", "Ari Vega"})
        input(name, name);

    OBSSourceAutoRelease audio = obs_source_create("plate_signal", "House audio", nullptr, nullptr);
    require(audio, "independent audio");
    obs_set_output_source(1, audio);
}
void respond(QMessageBox *box, QString label, QString shot = {}) {
#ifdef __linux__
    if (!shot.isEmpty())
        window->screen()
            ->grabWindow(0, 0, 0, window->width(), window->height())
            .save(dir + "/" + shot + ".png");
#endif
    for (auto *b : box->buttons())
        if (b->text().remove('&') == label) {
            b->click();
            return;
        }
    require(false, "button " + label);
}
void answer(QString text, QString label, QString shot = {}) {
    QTimer::singleShot(30, window, [=] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        require(box && box->text().contains(text), "dialog " + text);
        respond(box, label, shot);
    });
}
void plateMode(bool on) {
    auto *action = window->findChild<QAction *>("plateMode");
    require(action && action->isCheckable(), "Tools > Plate Mode");
    // Qt deliberately ignores QMessageBox window titles on macOS.
    // Limit the responder to this action's nested modal event loop.
    QObject enabling;
    if (on && !action->isChecked())
        QTimer::singleShot(35, &enabling, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            require(box->text().contains("[Plate] Scene A"), "setup confirmation: " + box->text());
            require(box->defaultButton() == box->button(QMessageBox::Cancel), "setup cancel default");
            for (auto *button : box->buttons())
                if (button->text().remove('&') == "Continue") {
                    button->click();
                    return;
                }
            require(false, "setup Continue button");
        });
    if (action->isChecked() != on)
        action->trigger();
    require(action->isChecked() == on, "Plate Mode toggled");
    for (auto *dock : {layers, layouts}) {
        require(dock->widget()->isEnabled() != on, "native editing state");
        require(dock->windowTitle().startsWith("Plate ") == on, "dock title");
    }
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
    layers = open("sourcesDock");
    layouts = open("scenesDock");
    if (qEnvironmentVariableIsSet("PLATE_SCENES") && qEnvironmentVariable("PLATE_SCENES") == "direct") {
        answer("[Plate] Scene A", "Cancel", "Setup");
        auto *mode = window->findChild<QAction *>("plateMode");
        mode->trigger();
        OBSSourceAutoRelease other = obs_get_source_by_name("[Plate] Scene A");
        require(!other && !mode->isChecked(), "first run cancel leaves collection untouched");
    }
    plateMode(true);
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
        obs->splitDockWidget(mixer, layouts, Qt::Horizontal);
        obs->splitDockWidget(layouts, layers, Qt::Horizontal);
        obs->resizeDocks({mixer, layers, layouts}, {200, 585, 200}, Qt::Horizontal);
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
void setTransition(bool fade, int duration, const char *effect = "fade_transition") {
    obs_frontend_source_list list{};
    obs_frontend_get_transitions(&list);
    bool found = false;
    for (size_t i = 0; i < list.sources.num; ++i) {
        auto *src = list.sources.array[i];
        if (qstrcmp(obs_source_get_unversioned_id(src), fade ? effect : "cut_transition") == 0) {
            obs_frontend_set_current_transition(src);
            found = true;
            break;
        }
    }
    obs_frontend_source_list_free(&list);
    if (fade)
        obs_frontend_set_transition_duration(duration);
    require(found, "native transition");
}
void take(bool fade = false, int duration = 2000) {
    setTransition(fade, duration);
    auto *button = transition();
    require(button->isEnabled(), "ready for native transition");
    button->click();
}
template <class T> T *widget(QString name) {
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();
    QApplication::sendPostedEvents();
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
void gripMenu(int row, bool keyboard = false) {
    auto *grip = widget<QLabel>("layerGrip" + QString::number(row));
    auto *area = layers->findChild<QWidget *>("plate-layers")->findChild<QScrollArea *>();
    area->ensureWidgetVisible(grip, 2, 2);
    if (keyboard) {
        QKeyEvent key(QEvent::KeyPress, Qt::Key_F10, Qt::ShiftModifier);
        QApplication::sendEvent(grip, &key);
        return;
    }
    auto pos = grip->rect().center();
    QContextMenuEvent menu(QContextMenuEvent::Mouse, pos, grip->mapToGlobal(pos));
    QApplication::sendEvent(grip, &menu);
}
void hoverAdd(int row) {
    auto *tail = widget<QWidget>("sourceTail" + QString::number(row));
    auto *add = tail->findChild<QPushButton *>();
    layers->findChild<QWidget *>("plate-layers")->findChild<QScrollArea *>()->ensureWidgetVisible(tail, 2, 2);
    auto bounds = tail->geometry();
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(tail, &leave);
    require(add && !add->isVisible(), "Add Source hidden outside lane");
    QEnterEvent enter({}, {}, {});
    QApplication::sendEvent(tail, &enter);
    require(add->isVisible() && add->isEnabled() && tail->geometry() == bounds, "stable Add Source hover");
    add->click();
}
void action(int row, QString key) {
    if (key == "source")
        hoverAdd(row);
    else if (key == "include" || key == "remove" || key == "collapse")
        gripMenu(row);
    else {
        QApplication::processEvents();
        for (auto *b : window->findChildren<QToolButton *>())
            if (b->isVisible() && b->objectName().startsWith("shot" + QString::number(row) + "_") &&
                b->accessibleName().contains("Active in Preview")) {
                b->customContextMenuRequested(b->rect().center());
                break;
            }
    }
    auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    require(m, QString("context menu for %1 on row %2").arg(key).arg(row));
    auto *a = m->findChild<QAction *>(key);
    require(a && a->isEnabled(), "menu action " + key);
    m->hide();
    a->trigger();
}
void frame(int row, QString key) {
    action(row, "geometry");
    auto *d = widget<QDoubleSpinBox>("positionX")->window();
    obs_video_info vi{};
    obs_get_video_info(&vi);
    double w = vi.base_width, h = vi.base_height;
    auto set = [&](const char *name, double v) {
        auto *f = d->findChild<QDoubleSpinBox *>(name);
        require(f, name);
        f->setValue(v);
    };
    bool right = key == "right", left = key == "left";
    d->findChild<QComboBox *>("boundsType")
        ->setCurrentIndex(right ? OBS_BOUNDS_SCALE_OUTER : OBS_BOUNDS_SCALE_INNER);
    set("boundsWidth", w * (right ? .25 : left ? .75 : 1));
    set("boundsHeight", right ? w * .25 : h * (left ? .75 : 1));
    d->findChild<QCheckBox *>("cropToBounds")->setChecked(right);
    set("positionX", right ? w * .75 : 0);
    set("positionY", right ? (h - w * .25) / 2 : left ? h * .125 : 0);
    d->close();
    QApplication::processEvents();
}
void enter(QString id, QString name, int row = 0) {
    if (id == "source")
        action(row, id);
    else
        click(id);
    auto *d = dialog<QInputDialog>();
    d->setTextValue(name);
    static_cast<QDialog *>(d)->accept();
}
void duplicate(int row, const QString &name) {
    action(row, "duplicate");
    auto *d = dialog<QInputDialog>();
    d->setTextValue(name);
    static_cast<QDialog *>(d)->accept();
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
QColor outline(QWidget *button) {
    auto image = button->grab().toImage();
    return image.pixelColor(image.width() / 2, 1);
}
void checkMatches() {
    click("layout0");
    // Camera and Camera + slides now agree on every included layer.
    action(2, "include");
    for (auto key : {"layout0", "layout1"}) {
        auto *button = widget<QPushButton>(key);
        require(button->accessibleName().contains("Active in Preview") &&
                    button->accessibleName().contains("Live on Program"),
                "all matching layouts report both buses");
    }
    action(2, "include");
    require(!widget<QPushButton>("layout1")->accessibleName().contains("Matches"),
            "re-included slides distinguish layouts");
}
void checkTiles() {
    auto *camera = tile(3, "Main camera");
    auto *square = tile(3, "Split camera");
    require(!camera->accessibleDescription().contains("staged framing") &&
                !camera->accessibleName().contains("Active in Preview") &&
                camera->accessibleName().contains("Live on Program") &&
                square->accessibleName().contains("Active in Preview") &&
                !square->accessibleName().contains("Live on Program"),
            "full and split tiles have separate tallies");
    auto red = outline(camera), green = outline(tile(2, "Split slides"));
    require(red.red() > red.green() + 80 && green.green() > green.red() + 70 &&
                red == outline(widget<QPushButton>("layout0")) &&
                green == outline(widget<QPushButton>("layout3")) &&
                red != outline(widget<QPushButton>("layout1")) &&
                green != outline(widget<QPushButton>("layout1")),
            "Program takes precedence and both docks use the same outline colors");
    cameraTile = canvasTile(3, "Split camera");
    slideTile = canvasTile(2, "Split slides");
    auto title = canvasTile(1, "Maya Chen");
    auto logo = canvasTile(0, "Field");
    // Transparent space shares the same checkerboard at the same canvas coordinates.
    require(delta(cameraTile, title, {0, 0, 230, 130}) == 0 &&
                delta(cameraTile, title, {18, 144, 67, 16}) > 18,
            "lower third occupies only the bottom of the canvas");
    require(delta(cameraTile, logo, {278, 9, 29, 11}) > 16 && delta(cameraTile, logo, {252, 27, 65, 15}) == 0,
            "logo in upper right");
    cameraTile.save(dir + "/tile-camera.png");
    slideTile.save(dir + "/tile-slide.png");
    blog(LOG_INFO, "[test] tile RGB margin %d slide %d", delta(cameraTile, slideTile, {20, 4, 180, 13}),
         delta(cameraTile, slideTile, {10, 40, 100, 70}));
    require(delta(cameraTile, slideTile, {20, 4, 180, 13}) < 4 &&
                delta(cameraTile, slideTile, {10, 40, 100, 70}) > 150,
            "slides fitted on left with margin");
    require(delta(cameraTile, title, {244, 57, 70, 64}) > 40, "camera on right");
}

int before;
void finish() {
    OBSSourceAutoRelease audio = obs_get_source_by_name("House audio");
    require(audio && obs_source_active(audio) && !obs_source_muted(audio) && sound > 4 && !doubled,
            "audio level");
#ifdef __linux__
    if (!qEnvironmentVariableIsSet("PLATE_RESTART") && !qEnvironmentVariableIsSet("PLATE_AUDIO")) {
        require(mediaBlocks > 10, "media has embedded audio");
        OBSSourceAutoRelease camera = obs_get_source_by_uuid(cameraId.toUtf8());
        require(obs_source_get_audio_mixers(camera) == 2 && !obs_source_muted(camera),
                "camera routing preserved");
        obs_source_remove_audio_capture_callback(camera, embedded, nullptr);
    }
    require(mediaLeak == 0, "embedded audio leaked into output");
    blog(LOG_INFO, "[rehearsal] embedded=%d leaked=%d", mediaBlocks.load(), mediaLeak.load());
#endif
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
// Use real pointer grabs on X11. Hosted desktop sessions deliver equivalent
// Qt events without relying on system-wide input permissions.
QPointer<QWidget> pressed;
QPoint dropPoint;
void pointerEvent(QEvent::Type type, QPoint point) {
#ifdef __linux__
    QStringList args{"mousemove", QString::number(point.x()), QString::number(point.y())};
    if (type == QEvent::MouseButtonPress)
        args << "mousedown" << "1";
    if (type == QEvent::MouseButtonRelease)
        args << "mouseup" << "1";
    require(QProcess::execute("xdotool", args) == 0, "dock mouse input");
    QApplication::sync();
#else
    if (!pressed)
        return;
    QMouseEvent event(type, pressed->mapFromGlobal(point), point,
                      type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(pressed, &event);
#endif
    QApplication::processEvents();
}
void beginDrag(QWidget *from, QWidget *to, QPoint offset) {
    pressed = from;
    auto *scroll = layouts->isAncestorOf(from)
                       ? layouts->findChild<QWidget *>("plate-layouts")->findChild<QScrollArea *>()
                       : layers->findChild<QWidget *>("plate-layers")->findChild<QScrollArea *>();
    // Opening a group scrolls a narrow dock to the right. Bring both
    // endpoints into view before sending a real desktop drag.
    scroll->ensureWidgetVisible(from, 2, 2);
    scroll->ensureWidgetVisible(to, 2, 2);
    dropPoint = to->mapToGlobal(to->rect().center() + offset);
    pointerEvent(QEvent::MouseButtonPress, from->mapToGlobal(from->rect().center()));
    pointerEvent(QEvent::MouseMove, dropPoint);
}
void releaseDrag() {
    pointerEvent(QEvent::MouseButtonRelease, dropPoint);
    pressed = nullptr;
}
// Software rendering can put the raw video callback several frames behind the
// OBS monitors. Give each Cut a bounded wait for the delivered picture.
void checkCut(QString name, QImage expected, void (*next)(), int retries = 40) {
    QImage output;
    {
        std::lock_guard guard(frameLock);
        output = latest;
    }
    bool matches = delta(output, expected) < 4;
    if (!matches && retries > 0) {
        QTimer::singleShot(100, [=] { checkCut(name, expected, next, retries - 1); });
        return;
    }
    output.save(dir + "/" + name + ".png");
    require(matches, "Cut output " + name);
    next();
}
void verifyOrder() {
    require(tile(2, "Main camera") && widget<QLabel>("summary3")->accessibleName().startsWith("Presentation"),
            "collapsed layer order");
    require(delta(b, sample("before-order-take")) < 3, "drag off air");
#ifdef __linux__
    auto *view = window->findChild<QWidget *>("preview");
    double k = qMin((view->width() - 20) / 1280., (view->height() - 20) / 720.);
    auto origin = view->mapToGlobal(
        QPoint(qRound(view->width() / 2. - 640 * k), qRound(view->height() / 2. - 360 * k)));
    auto picture = window->screen()
                       ->grabWindow(0, origin.x(), origin.y(), qRound(1280 * k), qRound(720 * k))
                       .toImage()
                       .scaled(320, 180);
    picture.save(dir + "/order-preview.png");
    require(delta(picture, a, {15, 40, 290, 85}) < 45, "native Preview shows foreground camera");
#endif
    screenshot("Plate-Order");
    {
        std::lock_guard guard(frameLock);
        require(!mismatch, "raw Program changed during drag");
        reference = {};
    }
    take();
    QTimer::singleShot(1000, [] {
        checkCut("order-taken", a, [] {
            click("layout3");
            take();
            QTimer::singleShot(1000, [] {
                checkCut("reordered-split", QImage(dir + "/split.png"), [] {
                    layers->close();
                    layouts->close();
                    obs_frontend_save();
                    QTimer::singleShot(600, finish);
                });
            });
        });
    });
}
void marquee(int row, QWidget *first) {
    auto *tail = widget<QWidget>("sourceTail" + QString::number(row));
    auto *area = layers->findChild<QWidget *>("plate-layers")->findChild<QScrollArea *>();
    auto start = QPoint(6, 6);
    area->ensureVisible(tail->x() + 6, tail->y() + 6, 10, 10);
    pressed = tail;
    dropPoint = first->mapToGlobal(first->rect().center());
    pointerEvent(QEvent::MouseButtonPress, tail->mapToGlobal(start));
    pointerEvent(QEvent::MouseMove, dropPoint);
    releaseDrag();
}
bool selected(QAbstractButton *tile) { return tile->accessibleDescription().startsWith("Selected."); }
void key(int code) {
    QApplication::setActiveWindow(window);
    auto *target = QApplication::focusWidget();
    require(target, "dock focus");
    QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
}
void modifier(QAbstractButton *tile, Qt::KeyboardModifiers mod) {
    QApplication::setActiveWindow(window);
    auto p = tile->rect().center();
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent e(type, p, tile->mapToGlobal(p), Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, mod);
        QApplication::sendEvent(tile, &e);
    }
}
QToolButton *groupButton(int row) {
    QApplication::processEvents();
    for (auto *b : layers->findChildren<QToolButton *>())
        if (b->isVisible() && b->objectName().startsWith("group" + QString::number(row) + "_"))
            return b;
    require(false, "missing group");
    return nullptr;
}
void option(QToolButton *button, QString key) {
    button->customContextMenuRequested(button->rect().center());
    auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    auto *a = m ? m->findChild<QAction *>(key) : nullptr;
    require(a && a->isEnabled(), "tile option " + key);
    m->hide();
    a->trigger();
}
void makeGroup(int row, QString a, QString b, QString name) {
    tile(row, a)->setFocus();
    key(Qt::Key_Escape);
    modifier(tile(row, a), Qt::ControlModifier);
    modifier(tile(row, b), Qt::ControlModifier);
    option(tile(row, b), "groupTiles");
    auto *d = dialog<QInputDialog>();
    require(d->textValue().isEmpty(), "no default group name");
    d->setTextValue(name);
    static_cast<QDialog *>(d)->accept();
}
void editTiles() {
    widget<QSlider>("thumbnailSize")->setValue(0);
    duplicate(0, "Copy one");
    duplicate(0, "Copy two");
    tile(0, "Field")->click();
    auto *first = tile(0, "Copy one"), *last = tile(0, "Copy two");
    modifier(last, Qt::ShiftModifier | Qt::ControlModifier);
    require(selected(first) && selected(last) && selected(tile(0, "Field")), "inclusive Shift range");
    modifier(first, Qt::ControlModifier);
    require(!selected(first) && selected(last), "toggle one tile");
    key(Qt::Key_Escape);
    require(!selected(last) && !selected(tile(0, "Field")), "escape deselects");
    makeGroup(1, "Maya Chen", "Jonas Ellis", "Speakers");
    makeGroup(0, "Copy one", "Copy two", "Brand");
    beginDrag(groupButton(0), groupButton(1), {});
    auto *line = widget<QWidget>("plateDropIndicator");
    require(line->width() == 3, "whole group can only reorder");
    key(Qt::Key_Escape);
    require(!line->isVisible(), "cancel clears insertion line");
    releaseDrag();
    option(groupButton(0), "ungroup");
    first = tile(0, "Copy one");
    last = tile(0, "Copy two");
    marquee(0, first);
    auto *area = layers->findChild<QWidget *>("plate-layers")->findChild<QScrollArea *>();
    require(selected(first) && selected(last) && !selected(tile(0, "Field")) &&
                tile(0, "Field")->accessibleName().contains("Active in Preview"),
            "marquee preserves preview");
    auto *head = groupButton(1);
    auto *plainGrip = widget<QLabel>("layerGrip0");
    auto *groupGrip = widget<QLabel>("layerGrip1");
    require(plainGrip->height() == groupGrip->height() &&
                head->mapToGlobal(QPoint()).y() ==
                    widget<QToolButton>("clearLayer1")->mapToGlobal(QPoint()).y(),
            "grouped and plain lanes align");
    auto gap = [](QWidget *left, QWidget *right) {
        return right->mapToGlobal(QPoint()).x() - left->mapToGlobal(QPoint()).x() - left->width();
    };
    const int spacing = gap(first, last);
    require(spacing > 0 && gap(widget<QToolButton>("clearLayer1"), head) == spacing &&
                gap(head, tile(1, "Ari Vega")) == spacing,
            "collapsed group uses the ordinary card gap on both sides");
    const auto before = head->geometry();
    screenshot("Plate-Before");
    beginDrag(first, head, {-head->width() / 2 + 5, 0});
    auto *marker = widget<QWidget>("plateDropIndicator");
    require(marker->width() == 3, "edge inserts beside group");
    screenshot("Plate-Edge");
    dropPoint = head->mapToGlobal(head->rect().center());
    pointerEvent(QEvent::MouseMove, dropPoint);
    require(marker->isVisible() && marker->width() > head->width() && marker->height() > head->height() &&
                head->geometry() == before,
            "center highlights whole group without resizing");
    screenshot("Plate-Join");
    pointerEvent(QEvent::MouseMove, layers->mapToGlobal(QPoint(1, 1)));
    require(!marker->isVisible(), "leaving clears drop target");
    pointerEvent(QEvent::MouseMove, dropPoint);
    require(marker->isVisible(), "returning restores drop target");
    releaseDrag();
    head = groupButton(1);
    require(!head->findChild<QToolButton *>("expandGroup")->isChecked() &&
                head->accessibleName().contains("Active in Preview"),
            "joined group stays closed and staged");
    screenshot("Plate-Joined");
    option(head, "ungroup");
    first = tile(1, "Copy one");
    last = tile(1, "Copy two");
    require(selected(first) && selected(last) && tile(1, "Jonas Ellis")->x() < first->x() &&
                first->x() < last->x() && first->accessibleName().contains("Active in Preview") &&
                last->accessibleName().contains("Active in Preview"),
            "append in original order and activate");
    // Both tiles precede the destination. Select in reverse to catch
    // selection-order appends and off-by-two errors around the next tile.
    makeGroup(1, "Copy one", "Copy two", "Brand");
    auto *maya = tile(1, "Maya Chen");
    maya->setFocus();
    key(Qt::Key_Escape);
    modifier(tile(1, "Jonas Ellis"), Qt::ControlModifier);
    modifier(maya, Qt::ControlModifier);
    beginDrag(maya, groupButton(1), {});
    releaseDrag();
    head = groupButton(1);
    auto *arrow = head->findChild<QToolButton *>("expandGroup");
    require(!arrow->isChecked(), "same-layer append stays closed");
    arrow->click();
    auto *previous = head;
    for (auto name : {"Copy one", "Copy two", "Maya Chen", "Jonas Ellis"}) {
        auto *member = tile(1, name);
        require(member->parentWidget() == head->parentWidget() && gap(previous, member) == spacing,
                "expanded member order and spacing");
        previous = member;
    }
    require(tile(1, "Ari Vega")->parentWidget() != head->parentWidget() &&
                tile(1, "Ari Vega")->x() > head->parentWidget()->x(),
            "following tile stays outside");
    option(head, "ungroup");
    tile(1, "Maya Chen")->click();
    first = tile(1, "Copy one");
    first->setFocus();
    key(Qt::Key_Escape);
    modifier(first, Qt::ControlModifier);
    modifier(tile(1, "Copy two"), Qt::ControlModifier);
    key(Qt::Key_Backspace);
    auto *box = dialog<QMessageBox>();
    require(box->text().contains("2 selected tiles"), "one confirmation for the group");
    box->button(QMessageBox::Cancel)->click();
    modifier(tile(1, "Copy two"), Qt::ControlModifier);
    modifier(tile(1, "Copy two"), Qt::ControlModifier);
    key(Qt::Key_Delete);
    dialog<QMessageBox>()->button(QMessageBox::Yes)->click();
    require(tile(0, "Field")->accessibleName().contains("Live on Program") &&
                tile(1, "Maya Chen")->accessibleName().contains("Active in Preview"),
            "shared originals retained");
    for (auto *b : area->widget()->findChildren<QToolButton *>())
        require(!b->accessibleName().startsWith("Copy "), "both duplicates removed");
    widget<QSlider>("thumbnailSize")->setValue(60);
}
void dragLayer() {
    auto *maya = tile(1, "Maya Chen"), *jonas = tile(1, "Jonas Ellis");
    require(maya->x() < jonas->x() && maya->accessibleName().contains("Active in Preview") &&
                !jonas->accessibleName().contains("Active in Preview"),
            "reorder without activating shot");
    beginDrag(jonas, widget<QLabel>("summary2"), QPoint());
    releaseDrag();
    require(tile(1, "Maya Chen")->accessibleName().contains("Active in Preview") &&
                tile(1, "Jonas Ellis")->x() > tile(1, "Maya Chen")->x(),
            "collapsed drop cancelled");
    editTiles();
    beginDrag(widget<QLabel>("layerGrip2"), widget<QLabel>("layerGrip3"), QPoint(0, 16));
    QTimer::singleShot(300, [] {
        require(widget<QWidget>("plateDropIndicator")->height() <= 4, "layer insertion mark");
        screenshot("Plate-Drag-Layer");
        releaseDrag();
        QTimer::singleShot(800, verifyOrder);
    });
}
void reorder() {
    {
        std::lock_guard guard(frameLock);
        reference = latest;
    }
    action(2, "collapse");
    widget<QSlider>("thumbnailSize")->setValue(60);
    require(tile(1, "Maya Chen")->findChild<QLabel *>("canvas")->size() == QSize(112, 63),
            "resize before drag");
    require(tile(1, "Jonas Ellis")->x() < tile(1, "Maya Chen")->x(), "initial title order");
    beginDrag(tile(1, "Jonas Ellis"), tile(1, "Maya Chen"), QPoint(40, 0));
    QTimer::singleShot(300, [] {
        require(widget<QWidget>("plateDropIndicator")->width() <= 4, "shot insertion mark");
        screenshot("Plate-Drag-Shot");
        releaseDrag();
        QTimer::singleShot(350, dragLayer);
    });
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
                reorder();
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

    layers->toggleViewAction()->trigger();
    layouts->toggleViewAction()->trigger();
    require(!layers->isVisible() && !layouts->isVisible(), "native Docks menu hides Plate");
    obs_frontend_set_preview_program_mode(false);
    QTimer::singleShot(1100, [] {
        require(delta(b, sample("closed")) < 3, "B survives dock and Studio Mode exit");
        showDocks();
        QTimer::singleShot(450, [] {
            require(widget<QPushButton>("layout3")->isEnabled() &&
                        !widget<QPushButton>("layout3")->accessibleName().contains("Preview"),
                    "normal mode has live controls only");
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
#ifdef __linux__
void drag(float x, float y, float u, float v, bool alt = false) {
    auto *w = window->findChild<QWidget *>("preview");
    require(w, "preview");
    auto center = w->mapToGlobal(QPoint(w->width() / 2, w->height() / 2));
    float k = qMin((w->width() - 20) / 1280.f, (w->height() - 20) / 720.f);
    auto point = [&](float x, float y) {
        return center + QPoint(qRound((x - 640) * k), qRound((y - 360) * k));
    };
    auto p = point(x, y), q = point(u, v);
    blog(LOG_INFO, "X pointer %d,%d -> %d,%d alt=%d", p.x(), p.y(), q.x(), q.y(), alt);
    QStringList args = {"mousemove", QString::number(p.x()), QString::number(p.y())};
    if (alt)
        args << "keydown" << "Alt_L";
    args << "mousedown" << "1" << "sleep" << "0.05" << "mousemove" << QString::number(q.x())
         << QString::number(q.y()) << "sleep" << "0.05"
         << "mouseup" << "1";
    if (alt)
        args << "keyup" << "Alt_L";
    require(QProcess::execute("xdotool", args) == 0, "pointer");
}
#endif
void fade() {
    require(delta(a, sample("staged")) < 3, "edits leaked to Program");
    tile(1, "Maya Chen")->click();
    tile(0, "Field")->click();
    click("layout2");
    before = sound;
    {
        std::lock_guard guard(frameLock);
        require(!mismatch, "raw Program changed during native edits");
        reference = {};
        fading = true;
    }
    beginDrag(tile(1, "Jonas Ellis"), tile(1, "Maya Chen"), QPoint(40, 0));
    take(true);
    releaseDrag();
    QTimer::singleShot(650, [] {
        auto *c = widget<QPushButton>("layout3");
        require(c->isEnabled() && !transition()->isEnabled(), "stable panel during native Take");
        require(tile(1, "Jonas Ellis")->x() < tile(1, "Maya Chen")->x(), "drag interrupted by Fade");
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
#ifdef __linux__
        OBSSourceAutoRelease pre = obs_frontend_get_current_preview_scene();
        auto *i = obs_scene_find_source(obs_scene_from_source(pre), "Presentation");
        require(i && obs_sceneitem_locked(i), "native destination locked");
        drag(412, 265, 523, 357);
#endif
    });
    QTimer::singleShot(3900, settle);
}
void resizeShots(bool large) {
    auto *slider = widget<QSlider>("thumbnailSize");
#ifdef __linux__
    QStyleOptionSlider option;
    option.initFrom(slider);
    option.orientation = Qt::Horizontal;
    option.state |= QStyle::State_Horizontal;
    option.minimum = slider->minimum();
    option.maximum = slider->maximum();
    option.sliderValue = option.sliderPosition = slider->value();
    const auto handle =
        slider->style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, slider);
    QPoint edge(large ? slider->width() - 1 : 0, handle.center().y());
    pointerEvent(QEvent::MouseButtonPress, slider->mapToGlobal(handle.center()));
    for (int n = 0; n < 20 && !slider->isSliderDown(); ++n) {
        QThread::msleep(5);
        QApplication::processEvents();
    }
    require(slider->isSliderDown(), "grab native slider handle");
    pointerEvent(QEvent::MouseMove, slider->mapToGlobal(edge));
    pointerEvent(QEvent::MouseButtonRelease, slider->mapToGlobal(edge));
#else
    slider->triggerAction(large ? QAbstractSlider::SliderToMaximum : QAbstractSlider::SliderToMinimum);
#endif
    auto *camera = tile(3, "Main camera");
    auto *shot = camera->findChild<QLabel *>("canvas");
    for (auto *label : camera->findChildren<QLabel *>())
        if (label != shot)
            require(camera->toolTip() == (label->text() == "Main camera" ? "" : "Main camera"),
                    "only clipped tiles show the full name");
    require(shot->size() == (large ? QSize(144, 81) : QSize(64, 36)) && shot->pixmap().size() == shot->size(),
            "resize 16:9 canvas");
}
void wideView() {
    screenshot("Plate-Large");
    action(1, "collapse");
    tile(1, "Maya Chen")->click();
#ifdef __linux__
    window->resize(1840, 1000);
    auto *obs = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    auto *scenes = obs->findChild<QDockWidget *>("scenesDock");
    auto *sources = obs->findChild<QDockWidget *>("sourcesDock");
    auto *mixer = obs->findChild<QDockWidget *>("mixerDock");
    auto *transitions = obs->findChild<QDockWidget *>("transitionsDock");
    if (scenes && sources && mixer && transitions) {

        obs->splitDockWidget(layers, transitions, Qt::Horizontal);
        obs->resizeDocks({mixer, layers, layouts, transitions}, {325, 720, 218, 230}, Qt::Horizontal);
        obs->resizeDocks({layers}, {490}, Qt::Vertical);
    }
#endif
    QTimer::singleShot(2000, [] {
        screenshot("Plate-Docks");
        action(0, "collapse");
        action(4, "collapse");
        widget<QSlider>("thumbnailSize")->setValue(40);
#ifdef __linux__
        gripMenu(1, true);
#endif
        QTimer::singleShot(350, [] {
#ifdef __linux__
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            require(menu && menu->findChild<QAction *>("layerColor") &&
                        menu->actions().first()->text() == "Collapse layer" &&
                        menu->findChild<QAction *>("include")->isChecked() &&
                        menu->findChild<QAction *>("remove")->isEnabled(),
                    "grip menu offers color, collapse, hold and protected removal");
            screenshot("Plate-Layer-Menu");
            menu->close();
            menu->findChild<QAction *>("remove")->trigger();
            auto *error = dialog<QMessageBox>();
            require(error->text().contains("Error code: 02."), "live layer guard");
            error->accept();
#endif
            tile(3, "Main camera")->click();
            frame(3, "right");
            for (auto id : {"layout0", "layout1"}) {
                click("layout3");
                click(id);
                require(tile(3, "Main camera")->accessibleName().contains("Active in Preview") &&
                            delta(canvasTile(3, "Main camera"), cameraTile, {8, 18, 205, 118}) < 5,
                        "both saved layouts follow the edited camera tile");
            }
            frame(3, "full");
            click("layout0");
            require(delta(canvasTile(3, "Main camera"), a, {12, 16, 240, 116}) < 52,
                    "full transform immediately updates the camera tile");
            enter("source", "Ari Vega", 1);
            enter("source", "Midnight");
            QTimer::singleShot(650, fade);
        });
    });
}
void compactView() {
    screenshot("Plate-Small");
    tile(1, "Jonas Ellis")->click();
    action(0, "collapse");
    action(1, "collapse");
    action(4, "collapse");
    resizeShots(true);
    auto labels = layers->findChild<QWidget *>("plate-layers")
                      ->findChild<QScrollArea *>()
                      ->widget()
                      ->findChildren<QLabel *>("summary1");
    require(labels.size() == 2 && labels[0]->accessibleName().contains("Jonas Ellis, Active in Preview") &&
                labels[1]->accessibleName().contains("Maya Chen, Live on Program") &&
                outline(labels[0]) == outline(widget<QPushButton>("layout3")) &&
                outline(labels[1]) == outline(widget<QPushButton>("layout0")),
            "collapsed preview and program");
    QTimer::singleShot(1000, wideView);
}
#ifdef __linux__
void gridView() {
    auto *obs = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    auto *first = widget<QPushButton>("layout0"), *second = widget<QPushButton>("layout1");
    require(first->x() == second->x() && first->y() < second->y(), "narrow layouts stack");
    obs->splitDockWidget(layouts, layers, Qt::Vertical);
    obs->resizeDocks({layouts}, {755}, Qt::Horizontal);
    obs->resizeDocks({layouts, layers}, {116, 392}, Qt::Vertical);
    QTimer::singleShot(700, [obs] {
        auto *first = widget<QPushButton>("layout0"), *last = widget<QPushButton>("layout3");
        screenshot("Plate-Grid");
        require(first->x() < last->x() && first->y() == last->y() && first->width() == last->width(),
                "shallow layouts share one row");
        obs->splitDockWidget(layouts, layers, Qt::Horizontal);
        obs->resizeDocks({layouts, layers}, {196, 585}, Qt::Horizontal);
        obs->resizeDocks({layers}, {420}, Qt::Vertical);
        QTimer::singleShot(700, compactView);
    });
}
#endif
void continued() {
    require(frames > 3, "raw output");
    require(a.pixelColor(6, 6).green() < 165, "A camera pixel");
    checkMatches();
#ifdef __linux__
    static_cast<QMainWindow *>(obs_frontend_get_main_window())->resizeDocks({layers}, {420}, Qt::Vertical);
#endif

    click("layout3");
    QTimer::singleShot(1200, [] {
        require(delta(a, sample("split-preview")) < 3, "split stays off air");
        checkTiles();
        resizeShots(false);
        QTimer::singleShot(800, [] {
            screenshot("Plate-On");
            auto *stock = layers->widget();
            auto geometry = layers->geometry();
            plateMode(false);
            require(layers->widget() == stock && layers->geometry() == geometry, "stock widget and position");
            QTimer::singleShot(600, [] {
                screenshot("Plate-Off");
                require(delta(a, sample("plate-off")) < 3, "disabling Plate retains Program");
                plateMode(true);
#ifdef __linux__
                QTimer::singleShot(1000, gridView);
#else
                QTimer::singleShot(1000, compactView);
#endif
            });
        });
    });
}
#ifdef __linux__
QWidget *nativeWindow(QString title) {
    for (auto *w : QApplication::topLevelWidgets())
        if (w != window && w->isVisible() && w->windowTitle().contains(title))
            return w;
    require(false, "native dialog " + title);
    return nullptr;
}
obs_sceneitem_t *probeImage() {
    OBSSourceAutoRelease pre = obs_frontend_get_current_preview_scene();
    auto *i = obs_scene_find_source(obs_scene_from_source(pre), "Artwork");
    require(i && obs_sceneitem_selected(i), "Plate selects native source");
    return i;
}
void compareEdit() {
    auto *i = probeImage();
    obs_transform_info t{};
    obs_sceneitem_get_info2(i, &t);
    obs_sceneitem_crop c{};
    obs_sceneitem_get_crop(i, &c);
    require(t.pos.x > 50 && t.pos.y > 50 && t.scale.x < .8 && t.scale.x > .5 && c.left > 20,
            "resize, move and Alt-crop");
    screenshot("Plate-Editing");
    action(0, "geometry");
    auto *d = widget<QDoubleSpinBox>("positionX")->window();
    d->findChild<QDoubleSpinBox *>("rotation")->setValue(12);
    d->findChild<QSpinBox *>("cropRight")->setValue(96);
    d->findChild<QSpinBox *>("cropTop")->setValue(24);
    d->findChild<QSpinBox *>("cropBottom")->setValue(15);
    QTimer::singleShot(450, [d] {
        screenshot("Plate-Transform");
        d->close();
        enter("saveLayout", "Edited");
        action(0, "geometry");
        auto *w = widget<QDoubleSpinBox>("rotation")->window();
        w->findChild<QDoubleSpinBox *>("rotation")->setValue(0);
        w->findChild<QSpinBox *>("cropRight")->setValue(0);
        w->close();
        click("clearLayer0");
        click("layout4");
        tile(0, "Artwork")->click();
        auto *i = probeImage();
        obs_transform_info t{};
        obs_sceneitem_get_info2(i, &t);
        obs_sceneitem_crop c{};
        obs_sceneitem_get_crop(i, &c);
        require(t.rot == 0 && c.left > 20 && c.right == 0 && c.top == 24 && c.bottom == 15,
                "layout recall keeps the tile's most recent native transform");
        require(delta(a, sample("after-drag")) == 0, "native gestures off Program");
        action(0, "remove");
        auto *confirm = dialog<QMessageBox>();
        require(confirm->text().contains("this layer") &&
                    confirm->defaultButton() == confirm->button(QMessageBox::Cancel),
                "layer removal confirms with Cancel as default");
        confirm->button(QMessageBox::Yes)->click();
        auto *l = widget<QPushButton>("layout4");
        QMetaObject::invokeMethod(l, "customContextMenuRequested", Qt::DirectConnection,
                                  Q_ARG(QPoint, QPoint()));
        auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        require(m, "layout menu");
        m->hide();
        m->actions().last()->trigger();
        dialog<QMessageBox>()->button(QMessageBox::Yes)->click();
        continued();
    });
}
void editInput() {
    click("addLayer");
    hoverAdd(0);
    auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    require(m, "source menu");
    auto *add = m->findChild<QAction *>("image_source");
    require(add, "Image in installed sources");
    QTimer::singleShot(350, [=] {
        screenshot("Plate-Add");
        m->hide();
        add->trigger();
        auto *n = dialog<QInputDialog>();
        n->setTextValue("Artwork");
        static_cast<QDialog *>(n)->accept();
        QTimer::singleShot(550, [] {
            auto *w = nativeWindow("Properties for 'Artwork'");
            for (auto *btn : w->findChildren<QPushButton *>())
                if (btn->text().contains("Browse")) {
                    QTimer::singleShot(300, [] {
                        auto *f = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                        require(f, "image file chooser");
                        f->setDirectory(dir);
                        f->findChild<QLineEdit *>("fileNameEdit")->setText("slides.png");
                        static_cast<QDialog *>(f)->accept();
                    });
                    btn->click();
                    w->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                    QTimer::singleShot(750, [] {
                        tile(0, "Artwork")->click();
                        probeImage();
                        drag(1280, 720, 840, 473);
                        QTimer::singleShot(450, [] {
                            drag(350, 230, 476, 352);
                            QTimer::singleShot(450, [] {
                                obs_transform_info t{};
                                obs_sceneitem_get_info2(probeImage(), &t);
                                drag(t.pos.x, t.pos.y + t.scale.y * 360, t.pos.x + 52,
                                     t.pos.y + t.scale.y * 360, true);
                                QTimer::singleShot(450, compareEdit);
                            });
                        });
                    });
                    return;
                }
            require(false, "native Browse");
        });
    });
}
#endif
void live() {
    a = sample("A");
    {
        std::lock_guard guard(frameLock);
        reference = a;
    }
#ifdef __linux__
    action(3, "filters");
    auto *d = dialog<QMessageBox>();
    require(d->windowTitle() == "Filters" &&
                d->text() ==
                    "This source is currently live. Changes to this source will also affect Program." &&
                d->button(QMessageBox::Open)->text() == "Continue" &&
                d->defaultButton() == d->button(QMessageBox::Cancel),
            "shared input confirmation");
    d->button(QMessageBox::Open)->click();
    QTimer::singleShot(450, [] {
        nativeWindow("Filters for 'Main camera'")->close();
        QTimer::singleShot(350, editInput);
    });
#else
    continued();
#endif
}

void arrange() {
    click("addLayer");
    enter("source", "Midnight");
    require(widget<QPushButton>("saveLayout")->isEnabled(), "new layers participate by default");
    click("addLayer");
    enter("source", "Main camera");
    click("addLayer");
    enter("source", "Presentation");
    click("clearLayer0");
    enter("saveLayout", "Camera");
    tile(0, "Presentation")->click();
    enter("saveLayout", "Camera + slides");
    click("clearLayer1");
    enter("saveLayout", "Slides");
    tile(1, "Main camera")->click();
    duplicate(1, "Split camera");
    frame(1, "right");
    duplicate(0, "Split slides");
    frame(0, "left");
    enter("saveLayout", "Split screen");
    for (int row = 0; row < 3; ++row)
        action(row, "include");
    auto *empty = widget<QPushButton>("layout3");
    empty->click();
    require(selected(empty) && !empty->findChild<QLabel *>("tileCaption")->isEnabled() &&
                empty->accessibleName() == "Split screen" && widget<QPushButton>("saveLayout")->isEnabled(),
            "ignored layers save without tally");
    for (int row = 0; row < 3; ++row)
        action(row, "include");
    click("layout0");
    click("addLayer");
    action(0, "include");
    enter("source", "Jonas Ellis");
    enter("source", "Maya Chen");
    click("addLayer");
    action(0, "include");
    enter("source", "Field");

    QTimer::singleShot(900, [] {
        require(sample("before").pixelColor(6, 6).green() < 10, "setup leaves original scene live");
        take();
        QTimer::singleShot(1700, live);
    });
}
// Exercise the same main-window URL handoff on all packaged builds.
void dropFile(const QString &path, bool allowed = true) {
    QMimeData data;
    data.setUrls({QUrl::fromLocalFile(dir + "/ignored.xyz"), QUrl::fromLocalFile(dir + "/" + path)});
    const QPoint pos(140, 160);
    QDragEnterEvent enter(pos, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(window, &enter);
    require(enter.isAccepted() == allowed, "file drag follows staging safety");
    if (!allowed)
        return;
    QDropEvent drop(pos, Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(window, &drop);
}
void dropStill() {
    auto prior = sample("before-drop");
    dropFile("slides.png");
    QTimer::singleShot(650, [prior] {
        require(tile(0, "slides.png")->accessibleName().contains("Active in Preview") &&
                    delta(sample("after-drop"), prior) == 0,
                "image dropped as shot off air");
        take(true, 250);
        QTimer::singleShot(1600, [] {
            require(tile(0, "slides.png")->accessibleName().contains("Program") &&
                        sample("still-on-air").pixelColor(6, 6).green() > 190,
                    "dropped image on Program");
            click("clearLayer0");
            click("layout0");
            require(widget<QPushButton>("addLayer")->isEnabled(), "can stage immediately after Fade");
            finish();
        });
    });
}
#ifdef __linux__
OBSSceneItem previewItem(const char *name) {
    OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
    return OBSSceneItem(obs_scene_find_source(obs_scene_from_source(preview), name));
}
void checkDockSwap() {
    auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    auto *original = layers->widget();
    auto title = layers->windowTitle();
    auto action = layers->toggleViewAction()->text();
    main->tabifyDockWidget(layouts, layers);
    layers->raise();
    plateMode(true);
    require(main->tabifiedDockWidgets(layers).contains(layouts), "tabbed docks kept");
    plateMode(false);
    require(main->tabifiedDockWidgets(layers).contains(layouts) && layers->widget() == original &&
                layers->windowTitle() == title && layers->toggleViewAction()->text() == action,
            "restored tabbed dock");
    layers->setFloating(true);
    layers->resize(310, 395);
    QApplication::processEvents();
    auto rect = layers->geometry();
    plateMode(true);
    QApplication::processEvents();
    auto *panel = layers->findChild<QWidget *>("plate-layers");
    require(layers->isFloating() && panel->geometry() == original->geometry(), "narrow floating Plate dock");
    plateMode(false);
    require(layers->isFloating() && layers->geometry() == rect && layers->widget() == original &&
                original->isEnabled(),
            "floating dock restored");
    layers->toggleViewAction()->trigger();
    plateMode(true);
    plateMode(false);
    require(!layers->isVisible(), "hidden dock stays hidden");
}
// OBS may add up to 960 ms of audio buffering in addition to decoder startup.
// Verify Preview immediately, then wait for measured output before Fading again.
void repeatMovieFade(int remaining) {
    if (nativeBlocks <= 10 && remaining > 0) {
        QTimer::singleShot(100, [remaining] { repeatMovieFade(remaining - 1); });
        return;
    }
    require(nativeBlocks > 10, "MOV audible before second Fade");
    int prior = nativeBlocks;
    take(true, 250);
    QTimer::singleShot(1200, [prior] {
        require(nativeBlocks > prior + 15 && !doubled, "movie plays once across repeated Fade");
        blog(LOG_INFO, "[rehearsal] MOV audible blocks %d before and %d after Fade", prior,
             nativeBlocks.load() - prior);
        click("layout0");
        plateMode(false);
        checkDockSwap();
        showDocks();
        // Compare still frames after the five-second clip has ended.
        QTimer::singleShot(3200, dropStill);
    });
}
void movieFade() {
    dropFile("Recording.mov");
    QTimer::singleShot(650, [] {
        auto movie = previewItem("Recording.mov");
        require(movie && widget<QPushButton>("addLayer")->isEnabled(), "native MOV staged");
        auto *src = obs_sceneitem_get_source(movie);
        require(obs_source_get_width(src) && !obs_source_active(src) && !mediaLeak,
                "inactive MOV shows a frame without playing audio");
        auto uuid = QString(obs_source_get_uuid(src));
        expectMovie = true;
        take(true, 250);
        QTimer::singleShot(1300, [uuid] {
            auto next = previewItem("Recording.mov");
            require(next && uuid == obs_source_get_uuid(obs_sceneitem_get_source(next)),
                    "same MOV source in next Preview");
            duplicate(0, "Inset movie");
            frame(0, "right");
            click("layout3");
            repeatMovieFade(25);
        });
    });
}
void handoff() {
    require(!window->findChild<QAction *>("plateMode")->isChecked(),
            "collection change restored native mode");
    showDocks();
    click("layout0");
    plateMode(false);
    auto jonas = previewItem("Jonas Ellis");
    auto maya = previewItem("Maya Chen");
    require(jonas && maya && obs_sceneitem_visible(maya), "native title items");
    obs_sceneitem_set_visible(jonas, true);
    plateMode(true);
    auto both = [&] {
        require(widget<QPushButton>("layout0")->isEnabled() &&
                    tile(1, "Jonas Ellis")->accessibleName().contains("Active in Preview") &&
                    tile(1, "Maya Chen")->accessibleName().contains("Active in Preview") &&
                    obs_sceneitem_visible(jonas) && obs_sceneitem_visible(maya),
                "native overlap retained");
    };
    both();
    click("layout3");
    both(); // Held titles are unaffected by other edits.
    click("layout0");
    tile(1, "Jonas Ellis")->click();
    require(!obs_sceneitem_visible(maya) && obs_sceneitem_visible(jonas), "resolve only the chosen lane");
    plateMode(false);
    OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
    auto *scene = obs_scene_from_source(preview);
    auto add = [&](const char *name, QString file) {
        OBSDataAutoRelease opts = obs_data_create();
        obs_data_set_string(opts, "file", (dir + "/" + file + ".png").toUtf8());
        OBSSourceAutoRelease source = obs_source_create("image_source", name, opts, nullptr);
        auto *item = obs_scene_add(scene, source);
        require(item, "native addition");
        return item;
    };
    auto *banner = add("Native banner", "banner");
    auto *badge = add("Native badge", "Field");
    require(banner && badge, "unexpected items staged");
    obs_sceneitem_remove(maya);
    plateMode(true);
    require(!previewItem("Native banner") && !previewItem("Native badge") && previewItem("Maya Chen"),
            "repair owned scene");
    tile(1, "Maya Chen")->click();
    click("layout0");
    require(delta(sample("native-offair"), QImage(dir + "/A.png")) < 4, "mode switch off air");
    movieFade();
}
#endif
void switchCollections() {
    obs_frontend_set_current_scene_collection("Spare");
    QTimer::singleShot(1300, [] {
        showDocks();
        QTimer::singleShot(500, [] {
            require(widget<QPushButton>("addLayer"), "separate collection starts empty");
            obs_frontend_set_current_scene_collection("Rehearsal");
            QTimer::singleShot(1900, [] {
                require(delta(sample("returned"), QImage(dir + "/A.png")) < 4, "collection round trip");
#ifdef __linux__
                handoff();
#else
                showDocks();
                dropStill();
#endif
            });
        });
    });
}
void editGrid() {
    auto button = [](int i) { return widget<QPushButton>("layout" + QString::number(i)); };
    auto *first = button(0), *second = button(1), *third = button(2), *last = button(3);
    require(first->x() == last->x() && last->y() > first->y(), "narrow layout grid");
    modifier(first, Qt::ControlModifier);
    modifier(third, Qt::ShiftModifier);
    modifier(second, Qt::ControlModifier);
    require(selected(first) && !selected(second) && selected(third) && first->isChecked() &&
                !second->isChecked() && third->isChecked(),
            "layout range and toggle");
    key(Qt::Key_Escape);
    require(!selected(first) && !selected(third), "clear layout selection");
    pressed = third->parentWidget();
    dropPoint = last->mapToGlobal(last->rect().center());
    pointerEvent(QEvent::MouseButtonPress, third->mapToGlobal(QPoint(5, -2)));
    pointerEvent(QEvent::MouseMove, dropPoint);
    releaseDrag();
    require(selected(last) && selected(third) && !selected(second), "marquee from grid gap");
    beginDrag(third, first, QPoint(-28, 0));
    releaseDrag();
    require(button(0)->accessibleName().startsWith("Spare") &&
                button(1)->accessibleName().startsWith("Test") && selected(button(0)) &&
                selected(button(1)) && button(2)->accessibleName().contains("Active in Preview"),
            "group drag preserves order, selection and Preview");
    key(Qt::Key_Backspace);
    auto *box = dialog<QMessageBox>();
    require(box->text().contains("2 selected layouts"), "one group confirmation");
    box->button(QMessageBox::Yes)->click();
    require(button(0)->accessibleName().startsWith("Mic") && button(1)->accessibleName().startsWith("Quiet"),
            "remaining layouts");
    auto *obs = static_cast<QMainWindow *>(obs_frontend_get_main_window());
    obs->resizeDocks({layouts, layers}, {520, 250}, Qt::Horizontal);
    QApplication::sync(); // Allow the viewport to settle before computing the next pointer path.
    first = button(0);
    second = button(1);
    require(first->x() < second->x() && first->y() == second->y(), "wide layout grid");
    beginDrag(second, first, QPoint(-24, 0));
    releaseDrag();
    require(button(0)->accessibleName().startsWith("Quiet") &&
                button(1)->accessibleName().contains("Active in Preview"),
            "reflowed drag leaves Mic staged");
    obs->resizeDocks({layouts, layers}, {190, 540}, Qt::Horizontal);
    obs->resizeDocks({layers}, {405}, Qt::Vertical);
}
// Sample the actual meter painted on top of the thumbnail. The right
// input is -24 dBFS (60% of the scale) and the left input is silent.
void checkMeter(int row, QString name, bool silence = false) {
    auto *strip = tile(row, name)->findChild<QWidget *>("audioMeter");
    require(strip && strip->isVisible() && strip->width() == 9, "stereo meter for " + name);
    auto im = strip->grab().toImage().scaled(strip->size());
    auto lit = [&](int x) {
        int n = 0;
        for (int y = 0; y < im.height(); ++y) {
            auto c = im.pixelColor(x, y);
            if (c.green() > 150 && c.green() > c.red() + 60)
                ++n;
        }
        return n;
    };
    float level = float(lit(6)) / (im.height() - 2);
    blog(LOG_INFO, "[audio] %s meter L%d R%.2f", qPrintable(name), lit(2), level);
    require(!lit(2) && std::abs(level - (silence ? 0.f : .6f)) < .08f, "source meter signal " + name);
}
// Global left, mic right. Both are native OBS inputs, only the mic is a tile.
void audioTiles(int step = 0) {
    static int prior;
    const bool swap = qEnvironmentVariable("PLATE_AUDIO") == "on";
    if (step) {
        const bool audible = (step >= 3 && step <= 5) || step >= 7;
        const float peak = rightPeak;
        blog(LOG_INFO, "[audio] tiles %d peak %.5f global blocks %d", step, peak, int(sound) - prior);
        require(std::abs(peak - (step == 8 ? .0625f
                                 : audible ? .03125f
                                           : 0.f)) < .002f &&
                    sound > prior + 4 && !doubled,
                "mic and global levels");
    }
    switch (step) {
    case 0: {
        click("addLayer");
        OBSDataAutoRelease settings = obs_data_create();
        obs_data_set_int(settings, "color", 0xffcc5522);
        obs_data_set_int(settings, "width", 1280);
        obs_data_set_int(settings, "height", 720);
        OBSSourceAutoRelease fill = obs_source_create("color_source_v3", "Set", settings, nullptr);
        enter("source", "Set");
        click("addLayer");
        click("addLayer");
        take();
        break;
    }
    case 1: {

        {
            std::lock_guard guard(frameLock);
            reference = latest;
            require(reference.pixelColor(90, 60).blue() > 140, "visible video behind mic");
        }
        widget<QSlider>("thumbnailSize")->setValue(0);
        hoverAdd(1);
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        auto *create = menu ? menu->findChild<QAction *>("plate_mic") : nullptr;
        require(create, "audio input in Add Source");
        menu->hide();
        create->trigger();
        auto *name = dialog<QInputDialog>();
#ifdef __linux__
        name->setTextValue("Set");
        answer("The name is already in use.", "OK");
        static_cast<QDialog *>(name)->accept();
        require(name->isVisible() && name->textValue() == "Set", "duplicate source name stays editable");
#endif
        name->setTextValue("Presenter");
        static_cast<QDialog *>(name)->accept();
        OBSSourceAutoRelease mic = obs_get_source_by_name("Presenter");
        require(mic && !obs_source_muted(mic), "created audio source");
        obs_source_set_volume(mic, .5f);
        auto *button = tile(1, "Presenter");
        button->customContextMenuRequested(button->rect().center());
        menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        require(menu && !menu->findChild<QAction *>("geometry") && menu->findChild<QAction *>("filters") &&
                    !canvasTile(1, "Presenter").isNull(),
                "audio icon, filters and no Edit Transform");
        menu->hide();
        action(0, "source");
        auto *reuse = dialog<QInputDialog>();
        require(!reuse->comboBoxItems().contains("House audio") &&
                    reuse->comboBoxItems().contains("Presenter"),
                "global device stays separate");
        reuse->setTextValue("Presenter");
        static_cast<QDialog *>(reuse)->accept();
        click("clearLayer0");
        enter("saveLayout", "Mic");
        click("clearLayer1");
        for (auto n : {"Quiet", "Spare", "Test"})
            enter("saveLayout", n);
        click("layout0");
        editGrid();
        break;
    }
    case 2:
        require(tile(1, "Presenter")->accessibleName().contains("Active in Preview"), "mic recalled");
        checkMeter(0, "Presenter");
        checkMeter(1, "Presenter");
        require(!tile(2, "Set")->findChild<QWidget *>("audioMeter"), "no meter on color source");
        quietMic = true;
        QTimer::singleShot(400, [] {
            checkMeter(1, "Presenter", true);
            quietMic = false;
            take(true, 250);
        });
        break;
    case 3:
        click("layout1");
        tile(0, "Presenter")->click();
        take(true, 250);
        break;
    case 4: {
        click("layout1");
        auto *mic = tile(1, "Presenter");
        auto id = mic->objectName().mid(6);
        beginDrag(mic, tile(0, "Presenter"), QPoint(20, 0));
        releaseDrag();
        require(widget<QToolButton>("shot0_" + id)->accessibleName().contains("Live on Program"),
                "live audio drag");
        action(0, "removeChoice");
        dialog<QMessageBox>()->button(QMessageBox::Yes)->click();
        click("layout0");
        break;
    }
    case 5:
        take();
        break;
    case 6:
        tile(0, "Presenter")->click();
        enter("saveLayout", "Return");
        take(true, 250);
        break;
    case 7: {
        click("layout2");
        OBSSourceAutoRelease guest = obs_source_create("plate_mic", "Guest", nullptr, nullptr);
        obs_source_set_volume(guest, .5f);
        enter("source", "Guest");
        modifier(tile(0, "Presenter"), Qt::ShiftModifier);
        enter("saveLayout", "Both");
        click("layout0");
        click("layout3");
        for (auto name : {"Presenter", "Guest"})
            require(tile(0, name)->accessibleName().contains("Active in Preview"), "multi-input recall");
        take(true, 250);
        break;
    }
    case 8:
        checkMeter(0, "Guest");
        screenshot("Plate-Meters");
        click("layout2");
        duplicate(0, "Second reference");
        modifier(tile(0, "Presenter"), Qt::ShiftModifier);
        take(true, 250);
        break;
    case 9: {
        checkMeter(0, "Second reference");
        checkMeter(0, "Presenter");
        click("layout2");
        take();
        break;
    }
    case 10: {
        click("layout2");
        makeGroup(0, "Presenter", "Second reference", "Host");
        auto *group = groupButton(0);
        require(group->findChildren<QWidget *>("audioMeter").size() == 1 &&
                    group->accessibleName().contains("Active in Preview") &&
                    !group->accessibleName().contains("Program"),
                "partial Program has no full-group tally");
        click("expandGroup");
        click("layout0");
        click("layout2");
        require(tile(0, "Presenter")->accessibleName().contains("Live on Program") &&
                    !tile(0, "Second reference")->accessibleName().contains("Program") &&
                    groupButton(0)->accessibleName().contains("Active in Preview"),
                "individual Program tallies and full Preview");
        QTimer::singleShot(400, window, [] {
            screenshot("Plate-Group");
            take(true, 250);
        });
        break;
    }
    case 11: {
        require(groupButton(0)->accessibleName().contains("Live on Program") &&
                    groupButton(0)->accessibleName().contains("Active in Preview"),
                "normalize partial swap only in Preview");
        {
            std::lock_guard guard(frameLock);
            require(!mismatch, "audio and layout edits leave video unchanged");
            reference = {};
        }
        finish();
        return;
    }
    }
    QTimer::singleShot(1550, [step] {
        require(rightPeak <= ((step == 7 || step == 8) ? .065f : .033f), "no doubled mic through transition");
        prior = sound;
        rightPeak = 0;
        QTimer::singleShot(480, [step] { audioTiles(step + 1); });
    });
}
// The house tone lives on the left. Both video inputs supply the right channel.
// Use a half-volume capture so replacing a movie, muting, or mixing it twice is observable.
void audioStep(int step = 0) {
    static int prior = 0;
    static const float expected[] = {0, 0, .0625f, .0625f, .03125f, .03125f, .03125f, 0, 0};
    static const char *names[] = {"setup", "preview",           "movie",   "inset", "capture",
                                  "held",  "unmanaged removed", "cleared", "hidden"};
    const int count = sound;
    if (step) {
        const auto peak = rightPeak.load();
        blog(LOG_INFO, "[audio] %s peak %.5f house blocks %d overlevel %d", names[step], peak, count - prior,
             doubled.load());
        require(std::abs(peak - expected[step]) < .002f && count > prior + 5 && !doubled, names[step]);
    }
    switch (step) {
    case 0: {
        OBSSceneAutoRelease bank = obs_scene_create("Inputs");
        OBSDataAutoRelease opts = obs_data_create();
        obs_data_set_string(opts, "local_file", (dir + "/Recording.mov").toUtf8());
        obs_data_set_bool(opts, "looping", true);
        obs_data_set_bool(opts, "restart_on_activate", false);
        OBSSourceAutoRelease clip = obs_source_create("ffmpeg_source", "Movie", opts, nullptr);
        OBSSourceAutoRelease device = obs_source_create("plate_camera", "Capture", nullptr, nullptr);
        require(clip && device && obs_scene_add(bank, clip) && obs_scene_add(bank, device), "audio inputs");
        obs_source_set_volume(device, .5f);
        OBSSourceAutoRelease base = obs_source_create("image_source", "Backdrop", nullptr, nullptr);
        require(base && obs_scene_add(bank, base), "base input");
        click("addLayer");
        require(widget<QPushButton>("saveLayout")->isEnabled(), "empty selection is a layout");
        enter("source", "Backdrop");
        click("clearLayer0");
        click("addLayer");
        enter("source", "Movie");
        enter("saveLayout", "Wide");
        duplicate(0, "Inset");
        frame(0, "right");
        enter("saveLayout", "Detail");
        click("layout0");
        break;
    }
    case 1:
        require(!nativeBlocks, "no Preview audio");
        break;
    case 2: {
        checkMeter(0, "Movie");
        checkMeter(0, "Inset");
        screenshot("Plate-Movie");
        const auto wide = sample("movie-wide");
        require(wide.pixelColor(45, 90).red() > 5, "wide movie on Program");
        {
            std::lock_guard guard(frameLock);
            reference = wide;
        }
        action(0, "removeChoice");
        dialog<QMessageBox>()->button(QMessageBox::Yes)->click();
        require(widget<QToolButton>("clearLayer0")->accessibleName().contains("Active in Preview"),
                "removed movie absent in Preview");
        rightPeak = 0;
        prior = sound;
        QTimer::singleShot(550, [] {
            require(std::abs(rightPeak - .0625f) < .002f && sound > prior + 5 && !doubled,
                    "movie audio and house continue after removing the on-air tile");
            click("layout1");
            {
                std::lock_guard guard(frameLock);
                require(!mismatch, "movie frames unchanged through deletion and recall");
                reference = {};
            }
            take(true, 250);
            QTimer::singleShot(1900, [] { audioStep(3); });
        });
        return;
    }
    case 3:
        require(sample("movie-inset").pixelColor(45, 90).red() < 5, "inset movie on Program");
        enter("source", "Capture");
        break;
    case 4:
        checkMeter(0, "Capture");
        action(0, "include");
        click("layout0");
        break;
    case 5: {
        plateMode(false);
        OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
        OBSSourceAutoRelease device = obs_get_source_by_name("Capture");
        require(obs_scene_add(obs_scene_from_source(preview), device), "same capture added natively");
        plateMode(true);
        break;
    }
    case 6:
        click("clearLayer0");
        break;
    case 7: {
        plateMode(false);
        OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
        obs_scene_enum_items(
            obs_scene_from_source(preview),
            [](obs_scene_t *, obs_sceneitem_t *i, void *) {
                obs_sceneitem_set_visible(i, false);
                return true;
            },
            nullptr);
        plateMode(true);
        break;
    }
    case 8: {
        OBSSourceAutoRelease inputs = obs_get_source_by_name("Inputs");
        auto *movie = obs_scene_find_source(obs_scene_from_source(inputs), "Movie");
        require(movie && obs_sceneitem_visible(movie), "other scene still references the movie");
        inputs = nullptr;
        finish();
        return;
    }
    }
    rightPeak = 0;
    if (step)
        take(true, 250);
    // Allow OBS's output buffer to settle, but also check for excess gain
    // across each Fade before measuring the steady state.
    QTimer::singleShot(1550, [step] {
        require(rightPeak <= qMax(expected[step], expected[step + 1]) + .002f, "duplicate audio during Fade");
        rightPeak = 0;
        prior = sound;
        QTimer::singleShot(600, [step] { audioStep(step + 1); });
    });
}
// The native display surround is separate from both OBS video buses.
// Record the painted margin when the desktop permits window capture.
QString surround() {
    auto *view = widget<QWidget>("preview");
    auto theme = view->property("displayBackgroundColor").value<QColor>();
    auto image = view->screen()->grabWindow(view->winId(), 3, 3, 4, 4).toImage();
    return (theme.isValid() ? theme.name() : "unknown") + "/" +
           (image.isNull() ? "unavailable" : image.pixelColor(1, 1).name());
}
// Compare the theme and painted pixels with no Plate module installed.
// Native selection can change the toolbar and resize the Preview display.
void stockPreview(int pass = 0, QStringList samples = {}) {
    if (!pass) {
        window = static_cast<QWidget *>(obs_frontend_get_main_window());
        require(!window->findChild<QAction *>("plateMode"), "stock OBS control");
        obs_frontend_set_preview_program_mode(true);
    } else {
        samples << surround();
        OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
        auto *scene = obs_scene_from_source(preview);
        require(scene, "stock Preview");
        if (pass == 1) {
            OBSSourceAutoRelease src = obs_source_create("color_source_v3", "Overlay", nullptr, nullptr);
            auto *item = src ? obs_scene_add(scene, src) : nullptr;
            require(item, "stock color source");
            obs_sceneitem_select(item, true);
        } else {
            auto *item = obs_scene_find_source(scene, "Overlay");
            require(item, "stock overlay");
            if (pass == 2)
                obs_sceneitem_select(item, false);
            else if (pass == 3)
                obs_sceneitem_set_visible(item, false);
            else {
                blog(LOG_INFO, "[rehearsal] PASS stock margin (empty, selected, deselected, hidden) %s",
                     qPrintable(samples.join(" -> ")));
                QTimer::singleShot(0, [] { window->close(); });
                return;
            }
        }
    }
    QTimer::singleShot(900, [=] { stockPreview(pass + 1, samples); });
}
// The last reusable tile is gone. Its lane still owns Clear and its
// returned picture, and adding the same input is a new choice.
void deleteLast(bool swap, QString margin) {
    click("layout3");
    action(0, "include");
    enter("saveLayout", "Blue only");
    auto old = tile(1, "Blue")->objectName();
    action(1, "removeChoice");
    dialog<QMessageBox>()->button(QMessageBox::Yes)->click();
    require(widget<QToolButton>("removed1")->accessibleName() == "Blue, Live on Program",
            "removed tile live tally");
    screenshot("Plate-Removed");
    auto preset = [] { return widget<QPushButton>("layout6")->accessibleName(); };
    require(preset().contains("Active in Preview") && !preset().contains("Live on Program"),
            "empty catalog still live");
    take();
    QTimer::singleShot(1500, [=] {
        action(1, "collapse");
        require(!widget<QLabel>("summary1")->accessibleName().contains("Blue"), "retired from summary");
        action(1, "collapse");
        require(widget<QToolButton>("clearLayer1")->accessibleName().contains("Active in Preview") &&
                    preset().contains("Active in Preview"),
                "empty lane tally");
        click("layout6");
        require(widget<QToolButton>("clearLayer1")->accessibleName().contains("Active in Preview"),
                "recall clears returned source");
        enter("source", "Blue", 1);
        auto *fresh = tile(1, "Blue");
        require(fresh->objectName() != old && !fresh->accessibleName().contains("Program") &&
                    !preset().contains("Active in Preview"),
                "new tile does not inherit deleted identity");
        click("layout6");
        require(widget<QToolButton>("clearLayer1")->accessibleName().contains("Active in Preview"),
                "old layout still clears");
        QTimer::singleShot(400, [=] {
            obs_remove_raw_video_callback(video, nullptr);
            blog(LOG_INFO,
                 "[rehearsal] PASS swap=%d Fade/Cut/Fade, live move, delete and take-back. Clear margin "
                 "(theme/pixel) %s",
                 swap, qPrintable(margin));
            window->close();
        });
    });
}
// Delete the moved on-air tile and an inactive framing of the same source.
// A native swap must retain even the item between overlapping layers.
void deletePair(bool swap, QImage live, QString margin) {
    tile(1, "Red")->click();
    enter("saveLayout", "Red moved");
    duplicate(1, "Red copy");
    enter("saveLayout", "Red copy");
    tile(1, "Red")->click();
    marquee(1, tile(1, "Red"));
    action(1, "removeChoice");
    auto *box = dialog<QMessageBox>();
    require(box->text().contains("2 selected tiles"), "batch deletion on air");
    box->button(QMessageBox::Yes)->click();
    auto clear = [] { return widget<QToolButton>("clearLayer1")->accessibleName(); };
    require(clear().contains("Active in Preview") && !clear().contains("Program"), "no false clear tally");
    for (auto id : {"layout4", "layout5"}) {
        click("layout3");
        click(id);
        require(clear().contains("Active in Preview") &&
                    !widget<QPushButton>(id)->accessibleName().contains("Program"),
                "deleted selection recalls an explicit clear");
    }
    click("layout3");
    QTimer::singleShot(600, [=] {
        require(sample("delete-live") == live, "deletion leaves the on-air composition alone");
        take(true, 350);
        QTimer::singleShot(1550, [=] {
            auto next = sample("delete-next");
            require(next.pixelColor(280, 90).blue() > 235 && widget<QPushButton>("saveLayout")->isEnabled(),
                    "only blue taken and no obsolete selection");
            click("clearLayer0");
            require(!layers->findChild<QToolButton *>("removed1"), "deleted tile retired");
            take();
            QTimer::singleShot(1500, [=] {
                require(sample("delete-back").pixelColor(280, 90).red() < 10, "removed tile cannot return");
                click("layout3");
                take();
                QTimer::singleShot(1450, [=] { deleteLast(swap, margin); });
            });
        });
    });
}
void movePair(bool swap, QString margin) {
    QTimer::singleShot(1500, [=] {
        const auto pair = sample("pair");
        require(pair.pixelColor(20, 90).blue() > 235 && pair.pixelColor(280, 90).red() > 235, "live pair");
        click("layout3");
        const auto id = "shot1_" + tile(0, "Red")->objectName().mid(6);
        beginDrag(tile(0, "Red"), tile(1, "Blue"), QPoint(10, 0));
        releaseDrag();
        auto *blue = tile(1, "Blue");
        auto *red = widget<QToolButton>(id);
        require(red->accessibleName().contains("Live on Program") &&
                    blue->accessibleName().contains("Live on Program") &&
                    blue->accessibleName().contains("Active in Preview") &&
                    widget<QPushButton>("layout3")->accessibleName().contains("Active in Preview"),
                "merged layout retains both shots");
        require(sample("pair-after-move") == pair, "move leaves Program alone");
        click("clearLayer1");
        modifier(tile(1, "Red"), Qt::ShiftModifier);
        modifier(tile(1, "Blue"), Qt::ShiftModifier);
        require(widget<QPushButton>("layout3")->accessibleName().contains("Active in Preview"),
                "shift toggles both");
        modifier(tile(1, "Blue"), Qt::ShiftModifier);
        require(!tile(1, "Blue")->accessibleName().contains("Active in Preview") &&
                    tile(1, "Red")->accessibleName().contains("Active in Preview"),
                "shift hides only blue");
        modifier(tile(1, "Blue"), Qt::ShiftModifier);
        auto *layout = widget<QPushButton>("layout3");
        layout->customContextMenuRequested(layout->rect().center());
        auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        require(popup && popup->actions().first()->text() == "Replace layout with current Preview",
                "update layout");
        popup->hide();
        popup->actions().first()->trigger();
        makeGroup(1, "Red", "Blue", "Pair");
        auto image = groupButton(1)->findChild<QLabel *>("canvas")->pixmap().toImage().scaled(320, 180);
        require(image.pixelColor(20, 90).blue() > 230 && image.pixelColor(280, 90).red() > 230,
                "group shows bounded red over blue");
        modifier(groupButton(1), Qt::ShiftModifier);
        require(widget<QToolButton>("clearLayer1")->accessibleName().contains("Active in Preview"),
                "toggle whole group off");
        groupButton(1)->click();
        require(widget<QPushButton>("layout3")->accessibleName().contains("Active in Preview"),
                "cue whole group");
        click("expandGroup");
        QTimer::singleShot(400, [=] {
            tile(1, "Red")->click();
            require(tile(1, "Blue")->accessibleName().contains("Active in Preview"),
                    "child selects without replacing group");
            beginDrag(tile(1, "Red"), tile(1, "Blue"), QPoint(-20, 0));
            releaseDrag();
            require(tile(1, "Red")->x() < tile(1, "Blue")->x() && sample("before-restack") == pair,
                    "group reorder stays off air");
            take(true, 350);
            QTimer::singleShot(1600, [=] {
                auto covered = sample("covered");
                require(covered.pixelColor(20, 90).blue() > 235 && covered.pixelColor(280, 90).blue() > 235,
                        "rightmost blue covers red");
                require(widget<QToolButton>(id)->accessibleName().contains("Active in Preview") &&
                            tile(1, "Blue")->accessibleName().contains("Active in Preview") &&
                            widget<QPushButton>("saveLayout")->isEnabled(),
                        "returned snapshot");
                take();
                QTimer::singleShot(1500, [=] {
                    require(sample("pair-back") == (swap ? pair : covered), "exact take-back");
                    click("clearLayer1");
                    click("layout3");
                    require(tile(1, "Blue")->accessibleName().contains("Active in Preview") &&
                                widget<QToolButton>(id)->accessibleName().contains("Active in Preview") &&
                                widget<QPushButton>("saveLayout")->isEnabled(),
                            "both shots kept in layout");
                    option(groupButton(1), "ungroup");
                    tile(1, "Red")->click(); // Ungroup leaves both selected for editing.
                    beginDrag(tile(1, "Red"), tile(1, "Blue"), QPoint(20, 0));
                    releaseDrag();
                    require(tile(1, "Blue")->x() < tile(1, "Red")->x(),
                            "ungrouped drag restores red above blue");
                    deletePair(swap, swap ? pair : covered, margin);
                });
            });
        });
    });
}
// Move an on-air overlay into its own background lane. The native swap
// must return the entire old picture, including the overlapping choices.
void moveLive(bool swap) {
    click("layout0");
    frame(0, "right");
    enter("source", "Blue", 1);
    enter("saveLayout", "Pair");
    widget<QSlider>("thumbnailSize")->setValue(0);
    QTimer::singleShot(600, [=] {
        auto before = surround();
        click("clearLayer0");
        click("clearLayer0");
        QTimer::singleShot(650, [=] {
            auto after = surround();
            require(before.section('/', 0, 0) == after.section('/', 0, 0), "Clear preserves Preview theme");
            require(tile(1, "Blue")->accessibleName().contains("Active in Preview") &&
                        !tile(0, "Red")->accessibleName().contains("Active in Preview"),
                    "Clear hides only the overlay");
            click("layout3");
            take();
            movePair(swap, before + " -> " + after);
        });
    });
}
// Exercise the actual Studio Mode swap preference, including the first Take
// from a non-Plate scene. Observe the journey, not only the final routing.
void swapTake(int pass) {
    const bool swap = qEnvironmentVariable("PLATE_SWAP") == "on";
    if (pass == 3)
        return moveLive(swap);
    // Reframe Red while its old position is on Program. A swap must restore
    // that old picture, but a subsequent recall must use the edited tile.
    auto position = [](bool edit) {
        OBSSourceAutoRelease scene = obs_frontend_get_current_preview_scene();
        auto *item = obs_scene_find_source(obs_scene_from_source(scene), "Red");
        require(item, "red tile");
        vec2 pos{};
        pos.x = 80;
        if (edit)
            obs_sceneitem_set_pos(item, &pos);
        obs_sceneitem_get_pos(item, &pos);
        return pos.x;
    };
    if (!pass)
        position(true);
    if (pass == 1 && swap)
        require(qAbs(position(false)) < 1, "old Program framing in swapped Preview");
    const bool blue = pass != 1;
    click(blue ? "layout1" : "layout0");
    if (!blue)
        require(qAbs(position(false) - 80) < 1, "recall retains edited framing");
    QTimer::singleShot(400, [=] {
        auto *timer = new QTimer(window);
        timer->setTimerType(Qt::PreciseTimer);
        QPointer<QPushButton> save = widget<QPushButton>("saveLayout");
        const auto rect = save->geometry();
        QPointer<QPushButton> button = widget<QPushButton>(blue ? "layout1" : "layout0");
        const auto initial = button->accessibleName();
        require(initial.contains("Active in Preview") && !initial.contains("Live on Program"),
                "staged tally");
        {
            std::lock_guard guard(frameLock);
            ramp.clear();
            sampleRamp = true;
        }
        QObject::connect(timer, &QTimer::timeout, [=, swapped = false]() mutable {
            OBSSourceAutoRelease scene = obs_frontend_get_current_preview_scene();
            auto *item = obs_scene_find_source(obs_scene_from_source(scene), blue ? "Blue" : "Red");
            require(item, "Preview tile during Take");
            bool showing = obs_sceneitem_visible(item);
            require(showing ? !swapped : swap, "Preview reversed or swapped unexpectedly");
            swapped = !showing;
            if (!transition()->isEnabled()) {
                require(save && save->isVisible() && (pass == 2 || save->geometry() == rect),
                        "controls stay put during Take");
                require(button && button->accessibleName() == initial, "tally held during Take");
            }
        });
        timer->start(16);
        take(blue, 600);
#ifdef __linux__
        if (pass == 2)
            QTimer::singleShot(120, [=] {
                auto *obs = static_cast<QMainWindow *>(obs_frontend_get_main_window());
                obs->resizeDocks({layouts, layers}, {520, 250}, Qt::Horizontal);
                QApplication::sync(); // Allow the viewport to settle before computing the next pointer path.
            });
#endif
        QTimer::singleShot(1750, [=] {
            timer->stop();
            timer->deleteLater();
#ifdef __linux__
            if (pass == 2)
                require(widget<QPushButton>("layout0")->x() < widget<QPushButton>("layout1")->x(),
                        "relayout across a Fade");
#endif
            auto *b = widget<QPushButton>(blue ? "layout1" : "layout0");
            require(button == b, "layout control remains in place after a Take");
            require(b->accessibleName().contains("Live on Program") &&
                        b->accessibleName().contains("Active in Preview") != swap,
                    "tally follows OBS swap setting");
            {
                std::lock_guard guard(frameLock);
                sampleRamp = false;
                int previous = -255;
                require(!ramp.isEmpty() && (blue ? -1 : 1) * ramp.first() < -235, "initial output color");
                for (int value : ramp) {
                    int current = (blue ? -1 : 1) * value;
                    require(current >= previous - 4, "Program reversed during Take");
                    previous = current;
                }
                require(previous > 235, "final output color");
            }
            swapTake(pass + 1);
        });
    });
}
void cancelTbar() {
    if (qEnvironmentVariable("PLATE_SWAP") == "on") {
        OBSSourceAutoRelease scene = obs_frontend_get_current_preview_scene();
        require(scene && !qstrcmp(obs_source_get_name(scene), "Rehearsal"), "ordinary Preview after swap");
        require(canvasTile(0, "Red").pixelColor(160, 90).red() > 235 &&
                    canvasTile(0, "Blue").pixelColor(160, 90).blue() > 235,
                "live and inactive tiles keep their thumbnails over an ordinary Preview");
    }
    click("layout1");
    QSlider *bar = nullptr;
    for (auto *s : window->findChildren<QSlider *>())
        if (s->isVisible() && s->orientation() == Qt::Horizontal && s->maximum() == 1023)
            bar = s;
    require(bar && !bar->value(), "native T-bar at rest");
    QPointer<QPushButton> blue = widget<QPushButton>("layout1");
    QPointer<QToolButton> clear = widget<QToolButton>("clearLayer0");
    const auto pos = blue->geometry(), shot = clear->geometry();
    auto check = [=](bool locked) {
        require(blue && clear && blue->isVisible() && clear->isVisible() && blue->geometry() == pos &&
                    clear->geometry() == shot && blue->accessibleName().contains("Active in Preview"),
                "T-bar retains controls and staged tally");
        OBSSourceAutoRelease scene = obs_frontend_get_current_preview_scene();
        auto *item = obs_scene_find_source(obs_scene_from_source(scene), "Blue");
        require(item && obs_sceneitem_visible(item) && obs_sceneitem_locked(item) == locked,
                locked ? "destination locked until T-bar release" : "cancel releases staged item");
    };
    // Drive OBS's own slider, including a pause at zero before release.
    bar->setSliderDown(true);
    bar->setValue(bar->maximum() / 2);
    QTimer::singleShot(1050, [=] {
        check(true);
        gripMenu(0);
        require(!QApplication::activePopupWidget(), "grip menu blocked during Take");
        auto *tail = widget<QWidget>("sourceTail0");
        QEvent leave(QEvent::Leave);
        QEnterEvent enter({}, {}, {});
        QApplication::sendEvent(tail, &leave);
        QApplication::sendEvent(tail, &enter);
        require(!tail->findChild<QPushButton *>()->isVisible(), "no new hover controls during Take");
        auto mid = sample("manual").pixelColor(160, 90);
        require(mid.red() > 40 && mid.blue() > 40, "partially mixed output");
        bar->setValue(0);
        QTimer::singleShot(500, [=] {
            check(true);
            bar->setSliderDown(false);
            QTimer::singleShot(1250, [=] {
                check(false);
                require(transition()->isEnabled() && sample("cancel").pixelColor(160, 90).red() > 235,
                        "cancellation returns to red Program");
                click("clearLayer0");
                require(widget<QToolButton>("clearLayer0")->accessibleName().contains("Active in Preview"),
                        "Clear immediately after cancel");
                click("layout0");
                require(tile(0, "Red")->accessibleName().contains("Active in Preview"),
                        "recall after cancel");
                blog(LOG_INFO, "[rehearsal] T-bar cancelled, Clear and recall restored");
                swapTake(0);
            });
        });
    });
}
void swapTest() {
    showDocks();
    obs_frontend_set_preview_program_mode(true);
    QTimer::singleShot(900, [] {
        click("addLayer"); // Background for the later live move.
        click("addLayer");
        click("clearLayer0");
        require(widget<QPushButton>("saveLayout")->isEnabled(), "empty layer is saved");
        for (auto name : {"Red", "Blue"}) {
            OBSDataAutoRelease settings = obs_data_create();
            obs_data_set_int(settings, "color", !qstrcmp(name, "Blue") ? 0xffff0000 : 0xff0000ff);
            obs_data_set_int(settings, "width", 1280);
            obs_data_set_int(settings, "height", 720);
            OBSSourceAutoRelease src = obs_source_create("color_source_v3", name, settings, nullptr);
            require(src, "color input");
            enter("source", name);
            enter("saveLayout", name);
        }
        click("clearLayer0");
        enter("saveLayout", "Clear");
        click("layout1");
        click("layout2");
        require(widget<QToolButton>("clearLayer0")->accessibleName().contains("Active in Preview") &&
                    !tile(0, "Blue")->accessibleName().contains("Active in Preview"),
                "clear preset recalled");
        click("layout0");
        take(true, 350);
        QTimer::singleShot(1800, cancelTbar);
    });
}
// Exercise the same buttons in a fresh, single-monitor OBS session.
void directSwitch(int step = 0) {
    static int prior;
    auto peak = rightPeak.load();
    auto color = sample("live-" + QString::number(step)).pixelColor(160, 90);
    blog(LOG_INFO, "[live] %d %s peak %.5f", step, qPrintable(color.name()), peak);
    if (step) {
        require(sound > prior + 4 && !doubled, "global audio while switching live");
        bool mic = (step >= 8 && step <= 14) || step == 16;
        require(std::abs(peak - (mic ? .03125f : 0.f)) < .002f, "live mic follows tiles");
    }
    auto press = [](QToolButton *b) {
        auto *view = layers->findChild<QWidget *>("plate-layers")->findChild<QScrollArea *>();
        view->ensureWidgetVisible(b, 2, 2);
#ifdef __linux__
        pressed = b;
        dropPoint = b->mapToGlobal(b->rect().center());
        pointerEvent(QEvent::MouseButtonPress, dropPoint);
        releaseDrag();
#else
        // Send the native Qt press/release pair without draining a slow
        // renderer's entire event queue before arming the 100 ms probe.
        modifier(b, Qt::NoModifier);
#endif
    };
    auto black = [] {
        for (auto *b : window->findChildren<QPushButton *>())
            if (b->isVisible() && b->text().startsWith("Fade to Black")) {
                b->click();
                return;
            }
        require(false, "native Fade to Black");
    };
    switch (step) {
    case 0: {
        require(!obs_frontend_preview_program_mode_active(), "fresh normal mode");
        click("addLayer");
        for (auto name : {"Red", "Blue", "Green"}) {
            OBSDataAutoRelease settings = obs_data_create();
            obs_data_set_int(settings, "color",
                             !qstrcmp(name, "Blue")    ? 0xffff0000
                             : !qstrcmp(name, "Green") ? 0xff00ff00
                                                       : 0xff0000ff);
            obs_data_set_int(settings, "width", 1280);
            obs_data_set_int(settings, "height", 720);
            OBSSourceAutoRelease src = obs_source_create("color_source_v3", name, settings, nullptr);
            enter("source", name);
        }
        OBSSourceAutoRelease mic = obs_source_create("plate_mic", "Host", nullptr, nullptr);
        obs_source_set_volume(mic, .5f);
        enter("source", "Host");
        widget<QSlider>("thumbnailSize")->setValue(0);
        setTransition(false, 0);
        break;
    }
    case 1:
        require(color.red() < 10 && color.blue() < 10,
                "setup and adding sources leave ordinary Program intact");
        press(tile(0, "Red"));
        break;
    case 2: {
        require(color.red() > 235 && tile(0, "Red")->accessibleName() == "Red, Live on Program",
                "live Cut and red tally");
        enter("saveLayout", "Red");
        setTransition(true, 900);
        std::lock_guard guard(frameLock);
        watchInterruption = true;
        break;
    }
    case 3: {
        {
            std::lock_guard guard(frameLock);
            watchInterruption = false;
            blog(LOG_INFO, "[live] red-blue=%d blue-green=%d stale=%d", enteringBlue, leavingBlue,
                 obsoleteFrames);
            require(!obsoleteFrames && leavingBlue > 0, "red must not blend with Green");
        }
        require(color.green() > 235 && tile(0, "Green")->accessibleName().contains("Program"),
                "interrupted Fade delivers Green");
        OBSSourceAutoRelease tr = obs_frontend_get_current_transition();
        require(!qstrcmp(obs_source_get_unversioned_id(tr), "fade_transition") &&
                    obs_frontend_get_transition_duration() == 900,
                "native setting retained");
        break;
    }
    case 4: {
        require(color.red() < 10 && color.blue() < 10 && color.green() < 10, "interrupt with Clear");
        setTransition(false, 0);
        press(tile(0, "Blue"));
        QTimer::singleShot(450, [] { enter("saveLayout", "Blue"); });
        break;
    }
    case 5: {
        makeGroup(0, "Red", "Host", "Presenter");
        auto *head = groupButton(0);
        auto *arrow = head->findChild<QToolButton *>("expandGroup");
        auto *canvas = head->findChild<QLabel *>("canvas");
        auto *other = tile(0, "Blue")->findChild<QLabel *>("canvas");
        require(arrow && canvas && other && head->rect().contains(arrow->geometry()) &&
                    !canvas->geometry().intersects(arrow->geometry()) && canvas->size() == other->size(),
                "group disclosure beside unchanged canvas inside card");
        press(arrow);
        setTransition(false, 0);
        break;
    }
    case 6:
        require(color.blue() > 235, "grouping and disclosure off air");
        {
            OBSSourceAutoRelease mic = obs_get_source_by_name("Host");
            obs_source_set_muted(mic, true);
        }
        press(groupButton(0));
        break;
    case 7: {
        require(color.red() > 235 && groupButton(0)->accessibleName().contains("Live on Program"),
                "group live");
        auto *meter = groupButton(0)->findChild<QWidget *>("audioMeter");
        require(meter && meter->isVisible(), "group meter");
        auto value = meter->grab().toImage().scaled(meter->size()).pixelColor(6, meter->height() - 4);
        blog(LOG_INFO, "[live] muted input %s, mixed peak %.5f", qPrintable(value.name()), peak);
        require(value.red() > 140 && value.red() == value.green() && value.green() == value.blue(),
                "muted input stays visible in gray");
        OBSSourceAutoRelease mic = obs_get_source_by_name("Host");
        obs_source_set_muted(mic, false);
        enter("saveLayout", "Presenter");
        screenshot("Plate-Live-Group");
        auto *head = groupButton(0);
        press(head->findChild<QToolButton *>("expandGroup"));
        obs_frontend_set_preview_program_mode(true);
        break;
    }
    case 8:
        require(color.red() > 235 && groupButton(0)->accessibleName().contains("Active in Preview"),
                "Studio starts from Program");
        click("layout1");
        break;
    case 9:
        require(color.red() > 235 && tile(0, "Blue")->accessibleName().contains("Active in Preview"),
                "no leak from Studio");
        obs_frontend_set_preview_program_mode(false);
        break;
    case 10:
        require(color.red() > 235 && !tile(0, "Blue")->accessibleName().contains("Preview"),
                "Studio exit retains Program");
        modifier(tile(0, "Blue"), Qt::ShiftModifier);
        break;
    case 11:
        require(color.blue() > 235, "Shift adds the right-hand shot");
        beginDrag(groupButton(0), tile(0, "Blue"), QPoint(22, 0));
        releaseDrag();
        break;
    case 12:
        require(color.red() > 235, "group drag changes live stacking");
        click("layout0");
        break;
    case 13: {
        require(color.red() > 235 && groupButton(0)->accessibleName().contains("Live on Program"),
                "earlier layout activates group");
        plateMode(false);
        OBSSourceAutoRelease scene = obs_frontend_get_current_scene();
        auto *red = obs_scene_find_source(obs_scene_from_source(scene), "Red");
        require(red && obs_sceneitem_visible(red), "native live scene");
        vec2 pos;
        vec2_set(&pos, 240, 0);
        obs_sceneitem_set_pos(red, &pos);
        plateMode(true);
        break;
    }
    case 14:
        require(color.red() > 235 && sample("live-moving").pixelColor(10, 90).red() < 10,
                "native live transform");
        click("clearLayer0");
        break;
    case 15:
        require(color.red() < 10 && color.blue() < 10, "live clear");
        click("layout0");
        break;
    case 16:
        require(color.red() > 235 && sample("live-recalled").pixelColor(10, 90).red() < 10,
                "recall keeps live framing");
        option(groupButton(0), "removeChoice");
        dialog<QMessageBox>()->button(QMessageBox::Yes)->click();
        break;
    case 17:
        require(color.red() < 10 && color.blue() < 10 &&
                    !tile(0, "Blue")->accessibleName().contains("Program"),
                "live group removal");
        press(tile(0, "Blue"));
        break;
    case 18:
        modifier(tile(0, "Green"), Qt::ShiftModifier);
        break;
    case 19:
        require(color.green() > 235, "second tile above first");
        {
            OBSDataAutoRelease settings = obs_data_create();
            obs_data_set_int(settings, "color", 0xff00ffff);
            OBSSourceAutoRelease src = obs_source_create("color_source_v3", "Yellow", settings, nullptr);
            enter("source", "Yellow");
        }
        break;
    case 20:
        modifier(tile(0, "Yellow"), Qt::ShiftModifier);
        break;
    case 21:
        require(color.green() > 235 && color.red() > 235, "third tile above second");
        makeGroup(0, "Blue", "Yellow", "Pair");
        break;
    case 22:
        require(sample("grouped") == QImage(dir + "/live-21.png").convertToFormat(QImage::Format_RGBA8888),
                "nonadjacent grouping preserves exact picture");
        click("layout1");
        break;
    case 23:
        require(color.green() > 235 && color.red() > 235 &&
                    groupButton(0)->accessibleName().contains("Live on Program"),
                "earlier layout recalls whole pair");
        setTransition(true, 900, "swipe_transition");
        break;
    case 24: {
        press(tile(0, "Green"));
        QTimer::singleShot(150, Qt::PreciseTimer, [=] {
            OBSSourceAutoRelease tr = obs_get_output_source(0);
            OBSSourceAutoRelease target = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
            require(target && !qstrcmp(obs_source_get_unversioned_id(tr), "swipe_transition"),
                    "native Swipe");
            // A repeat of the current target cannot retire the transition.
            tile(0, "Green")->click();
            OBSSourceAutoRelease pending = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
            require(target.Get() == pending.Get(), "no-op leaves Swipe running");
            press(groupButton(0));
            QTimer::singleShot(160, Qt::PreciseTimer, [=] {
                OBSSourceAutoRelease tr = obs_get_output_source(0);
                OBSSourceAutoRelease b = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
                require(b, "second Swipe running");
                press(widget<QToolButton>("clearLayer0"));
            });
        });
        QTimer::singleShot(1800, [] { directSwitch(25); });
        return;
    }
    case 25: {
        require(color.red() < 10 && color.green() < 10 && color.blue() < 10 &&
                    widget<QToolButton>("clearLayer0")->accessibleName().contains("Live on Program"),
                "third click completes Swipe to black");
        setTransition(false, 0);
        option(groupButton(0), "ungroup");
        press(tile(0, "Blue"));
        break;
    }
    case 26:
        require(color.blue() > 235, "one active member before grouping");
        makeGroup(0, "Blue", "Yellow", "Pair");
        break;
    case 27: {
        require(color.green() > 235 && color.red() > 235 &&
                    groupButton(0)->accessibleName().contains("Live on Program"),
                "grouping one live member takes whole group");
        setTransition(true, 350);
        beginDrag(tile(0, "Green"), groupButton(0), {});
        releaseDrag();
        break;
    }
    case 28:
        require(color.green() > 235 && color.red() < 10 &&
                    groupButton(0)->accessibleName().contains("Live on Program"),
                "new rightmost member takes live over Yellow");
        setTransition(false, 0);
        click("clearLayer0");
        break;
    case 29:
        require(color.green() < 10 && color.blue() < 10 && color.red() < 10, "clear appended group");
        click("layout1");
        break;
    case 30: {
        require(color.green() > 235 && color.red() < 10 &&
                    groupButton(0)->accessibleName().contains("Live on Program"),
                "previous layout recalls appended group");
        OBSSourceAutoRelease green = obs_get_source_by_name("Green");
        require(green, "native source before removal");
        obs_source_remove(green);
        break;
    }
    case 31:
        for (auto *b : layers->findChildren<QToolButton *>())
            require(!b->isVisible() || !b->accessibleName().startsWith("Green"),
                    "deleted source retires tile");
        obs_frontend_set_preview_program_mode(true);
        break;
    case 32: {
        require(color.green() > 235 && color.red() > 235, "entered Studio on yellow");
        plateMode(false);
        OBSSourceAutoRelease pg = obs_frontend_get_current_scene();
        obs_frontend_set_current_preview_scene(pg);
        // Native staging in the public scene can differ from the private
        // snapshot on Program even when the scene names match.
        auto *s = obs_scene_from_source(pg);
        for (auto *n : {"Blue", "Yellow"}) {
            auto *it = obs_scene_find_source(s, n);
            require(it, "visible group before detach");
            obs_sceneitem_set_visible(it, false);
        }
        plateMode(true);
        OBSSourceAutoRelease pv = obs_frontend_get_current_preview_scene();
        require(pv.Get() == pg.Get() &&
                    widget<QToolButton>("clearLayer0")->accessibleName().contains("Active in Preview"),
                "adopt public staging in place");
        break;
    }
    case 33:
        require(color.green() > 235 && color.red() > 235, "private Program preserved");
        groupButton(0)->click();
        black();
        break;
    case 34:
        require(color.green() < 10 && color.red() < 10, "faded to black");
        plateMode(false);
        plateMode(true);
        break;
    case 35:
        require(color.green() < 10 && color.red() < 10, "Plate respects black");
        black();
        break;
    case 36:
        require(color.green() > 235 && color.red() > 235, "native return from black");
        click("clearLayer0");
        require(widget<QToolButton>("clearLayer0")->accessibleName().contains("Active in Preview"),
                "editable after black");
        finish();
        return;
    }
    if (step == 2 || step == 3) {
        QPointer<QToolButton> origin = tile(0, step == 2 ? "Red" : "Green");
        QPointer<QToolButton> busy = step == 2 ? tile(0, "Green") : widget<QToolButton>("clearLayer0");
        press(tile(0, step == 2 ? "Blue" : "Red"));
        QTimer::singleShot(150, Qt::PreciseTimer, [=] {
            OBSSourceAutoRelease tr = obs_get_output_source(0);
            OBSSourceAutoRelease target = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
            OBSSource dst = target.Get();
            require(dst && origin && busy && origin->isVisible() && busy->isVisible() &&
                        origin->accessibleName().contains("Live on Program"),
                    "transition stable before interruption");
            blog(LOG_INFO, "[live] attempt %s at %.3f", step == 2 ? "Green" : "Clear",
                 obs_transition_get_time(tr));
            press(busy);
            QTimer::singleShot(85, [=] {
                OBSSourceAutoRelease tr = obs_get_output_source(0);
                OBSSourceAutoRelease a = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_A);
                OBSSourceAutoRelease b = obs_transition_get_source(tr, OBS_TRANSITION_SOURCE_B);
                require(a.Get() == dst.Get() && b, "previous destination becomes only outgoing scene");
            });
        });
    }
    QTimer::singleShot(step == 2 || step == 3 ? 1150 : 780, [step] {
        prior = sound;
        rightPeak = 0;
        QTimer::singleShot(470, [step] { directSwitch(step + 1); });
    });
}
void start() {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    if (qEnvironmentVariableIsSet("PLATE_BASELINE"))
        return stockPreview();
    video_scale_info vi{VIDEO_FORMAT_RGBA, 320, 180, VIDEO_RANGE_FULL, VIDEO_CS_709};
    obs_add_raw_video_callback(&vi, video, nullptr);
    if (qEnvironmentVariableIsSet("PLATE_RECOVERY")) {
        window = static_cast<QWidget *>(obs_frontend_get_main_window());
        auto *mode = window->findChild<QAction *>("plateMode");
        const QString action = qEnvironmentVariable("PLATE_RECOVERY");
        const bool reset = action != "cancel";
        QList<QPair<QString, QString>> steps{{"Could not read", reset ? "Reset Plate" : "Cancel"}};
        if (reset)
            steps.emplaceBack("Remove Plate scenes", "Reset Plate");
        if (action == "conflict" || action == "active")
            steps.emplaceBack(action == "conflict" ? "Error code: 14." : "Error code: 10.", "OK");
        // Each exec() runs its own event loop. Wait for the next visible
        // dialog rather than guessing when the previous one will close.
        QTimer responder;
        int polls = 0;
        QObject::connect(&responder, &QTimer::timeout, &responder, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            require(!steps.isEmpty(), "unexpected recovery prompt");
            if (!box || !box->isVisible() || !box->text().contains(steps.first().first)) {
                require(++polls < 200, "waiting for " + steps.first().first + ", saw " +
                                           (box ? box->text() : QString("no dialog")));
                return;
            }
            auto next = steps.takeFirst();
            if (steps.isEmpty())
                responder.stop();
            respond(box, next.second, next.first == "Could not read" ? "Recovery" : "");
        });
        responder.start(40);
        mode->trigger();
        require(steps.isEmpty(), "missing recovery prompt");
        require(!mode->isChecked(), "unreadable state kept inactive");
        obs_remove_raw_video_callback(video, nullptr);
        blog(LOG_INFO, "[rehearsal] PASS unreadable configuration");
        QTimer::singleShot(440, window, &QWidget::close);
        return;
    }
    if (qEnvironmentVariableIsSet("PLATE_PLACEHOLDER")) {
        showDocks();
        require(tile(0, "Offline input"), "placeholder kept in Layers");
        OBSSourceAutoRelease src = obs_get_source_by_name("Offline input");
        require(src && obs_obj_invalid(src), "real OBS input placeholder");
        obs_remove_raw_video_callback(video, nullptr);
        blog(LOG_INFO, "[rehearsal] PASS unavailable plugin retained");
        QTimer::singleShot(420, window, &QWidget::close);
        return;
    }
    if (qEnvironmentVariableIsSet("PLATE_SWAP"))
        return swapTest();
    if (qEnvironmentVariable("PLATE_SCENES") == "direct" || qEnvironmentVariable("PLATE_SCENES") == "copy") {
        obs_frontend_set_preview_program_mode(true);
        QTimer::singleShot(800, [] {
            showDocks();
            const int index = qEnvironmentVariable("PLATE_SCENES") == "direct" ? 0 : 1;
            auto *mode = window->findChild<QAction *>("plateMode");
            auto test = [&](QString label) {
                for (auto *bar : window->findChildren<QSlider *>()) {
                    if (bar->property("class") != "slider-tbar" && bar->maximum() != 1023)
                        continue;
                    for (auto *b : bar->parentWidget()->findChildren<QPushButton *>(
                             QString(), Qt::FindDirectChildrenOnly)) {
                        if (b->property("class") != "icon-dots-vert" &&
                            b->property("themeID") != "menuIconSmall")
                            continue;
                        QTimer::singleShot(50, window, [=] {
                            auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                            require(m && m->actions().size() == 3 && m->actions().at(0)->isChecked() &&
                                        !m->actions().at(1)->isChecked(),
                                    "native preferences corrected");
                            auto *a = m->actions().at(index);
                            m->close();
                            answer("will disable Plate Mode.", label, label == "Cancel" ? "Preference" : "");
                            a->trigger();
                        });
                        b->click();
                        return;
                    }
                }
                require(false, "native settings button");
            };
            test("Cancel");
            require(mode->isChecked(), "setting cancellation keeps Plate active");
            test("Continue");
            require(!mode->isChecked(), "setting continuation disables Plate");
            plateMode(true);
            test("Cancel");
            OBSSourceAutoRelease pre = obs_frontend_get_current_preview_scene(),
                                 pg = obs_frontend_get_current_scene();
            require(pre && pre.Get() == pg.Get() && !qstrcmp(obs_source_get_name(pg), "Rehearsal"),
                    "setup preserves monitors");
            click("addLayer");
            action(0, "remove");
            require(!layers->findChild<QWidget *>("layerGrip0"), "remove empty without confirmation");
            screenshot("Guard-" + qEnvironmentVariable("PLATE_SCENES"));
            obs_remove_raw_video_callback(video, nullptr);
            blog(LOG_INFO, "[rehearsal] PASS duplication guard");
            window->close();
        });
        return;
    }
    audio_convert_info ai{48000, AUDIO_FORMAT_FLOAT_PLANAR, SPEAKERS_STEREO};
    obs_add_raw_audio_callback(0, &ai, testAudio, nullptr);
    if (qEnvironmentVariableIsSet("PLATE_AUDIO")) {
        expectMovie = true;
        if (qEnvironmentVariable("PLATE_AUDIO") == "reload") {
            showDocks();
            QTimer::singleShot(2200, [] {
                require(groupButton(0)->accessibleName().startsWith("Host"), "group name restored");
                option(groupButton(0), "ungroup");
                OBSSourceAutoRelease mic = obs_get_source_by_name("Presenter");
                require(mic && obs_source_get_volume(mic) == .5f && std::abs(rightPeak - .03125f) < .002f &&
                            tile(0, "Presenter")->accessibleName().contains("Live on Program") &&
                            widget<QPushButton>("layout0")->accessibleName().startsWith("Quiet"),
                        "audio, source settings and layout order after restart");
                click("layout0");
                require(widget<QToolButton>("clearLayer0")->accessibleName().contains("Active in Preview"),
                        "restored Quiet layout");
                click("layout3");
                require(tile(0, "Presenter")->accessibleName().contains("Active in Preview") &&
                            tile(0, "Guest")->accessibleName().contains("Active in Preview"),
                        "restored pair");
                click("layout2");
                require(tile(0, "Presenter")->accessibleName().contains("Active in Preview") &&
                            !tile(0, "Guest")->accessibleName().contains("Active in Preview"),
                        "restored mic selection");
                mic = nullptr;
                finish();
            });
            return;
        }
        OBSSourceAutoRelease house = obs_source_create("plate_signal", "House audio", nullptr, nullptr);
        obs_set_output_source(1, house);
        showDocks();
        if (qEnvironmentVariable("PLATE_AUDIO") == "live") {
            QTimer::singleShot(950, [] { directSwitch(); });
            return;
        }
        obs_frontend_set_preview_program_mode(true);
        QTimer::singleShot(1000, [] {
            if (qEnvironmentVariable("PLATE_AUDIO") == "1")
                audioStep();
            else
                audioTiles();
        });
        return;
    }
    if (qEnvironmentVariableIsSet("PLATE_RESTART")) {
        showDocks();
        QTimer::singleShot(1600, [] {
            require(delta(sample("restart"), QImage(dir + "/split.png")) < 4, "Program restored");
            require(tile(2, "Split camera")->accessibleName().contains("Program"),
                    "layer order and tally restored");
            require(tile(1, "Maya Chen")->x() < tile(1, "Jonas Ellis")->x(), "shot order restored");
            require(widget<QSlider>("thumbnailSize")->value() == 60 &&
                        widget<QLabel>("summary3")->accessibleName().startsWith("Split slides") &&
                        !layers->findChild<QWidget *>("sourceTail3"),
                    "dock preferences restored");
            click("layout0");
            take();
            QTimer::singleShot(1400, [] {
                require(delta(sample("recalled"), QImage(dir + "/A.png")) < 4, "camera recalled");
                plateMode(false);
                OBSSourceAutoRelease normal = obs_get_source_by_name("Rehearsal");
                require(normal, "ordinary scene available");
                obs_frontend_set_current_preview_scene(normal);
                QTimer::singleShot(650, [] {
                    OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
                    require(preview && !qstrcmp(obs_source_get_name(preview), "Rehearsal"),
                            "native scene staged with Plate off");
                    require(delta(sample("before-fallback"), QImage(dir + "/A.png")) < 4,
                            "fallback only staged");
                    take();
                    QTimer::singleShot(1200, [] {
                        require(sample("fallback").pixelColor(6, 6).green() < 10, "normal scene output");
                        plateMode(true);
                        QTimer::singleShot(450, [] {
                            click("layout0");
                            take();
                            QTimer::singleShot(1300, switchCollections);
                        });
                    });
                });
            });
        });
    } else {
        setup();
        QTimer::singleShot(650, [] {
            showDocks();
            dropFile("unsupported.xyz", false);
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
    info.id = "plate_mic";
    info.get_name = [](void *) { return "Rehearsal mic"; };
    obs_register_source(&info);
    info.id = "plate_camera";
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_AUDIO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = [](void *) { return "Rehearsal capture"; };
    info.get_width = [](void *) { return 320u; };
    info.get_height = [](void *) { return 180u; };
    info.video_render = [](void *, gs_effect_t *) {};
    obs_register_source(&info);
    obs_frontend_add_event_callback(event, nullptr);
    return true;
}
