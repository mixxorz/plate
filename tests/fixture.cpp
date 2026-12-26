// CI-only frontend driver. Never installed with the plugin.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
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
QAction *tools;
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
    OBSSourceAutoRelease out = obs_source_create("plate_output", "Plate Program", nullptr, nullptr);
    OBSSourceAutoRelease audio = obs_source_create("plate_signal", "House audio", nullptr, nullptr);
    require(out && audio && obs_scene_add(scene, out) && obs_scene_add(scene, audio),
            "operator output scene");
}
void openPlate() {
    auto *obs = static_cast<QWidget *>(obs_frontend_get_main_window());
    for (auto *a : obs->findChildren<QAction *>())
        if (a->text() == "Plate")
            tools = a;
    require(tools, "Tools > Plate");
    tools->trigger();
    window = obs->findChild<QWidget *>("plate");
    require(window && window->isVisible(), "window opens");
    window->resize(1400, 960);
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
QPushButton *tile(int row, QString text) {
    QApplication::processEvents();
    for (auto *b : window->findChildren<QPushButton *>())
        if (b->isVisible() && b->objectName().startsWith("shot" + QString::number(row) + "_") &&
            b->text() == text)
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
void enter(QString id, QString name) {
    click(id);
    auto *d = dialog<QInputDialog>();
    d->setTextValue(name);
    static_cast<QDialog *>(d)->accept();
}
void image(QString name) {
    click("image");
    auto *d = dialog<QFileDialog>();
    d->setDirectory(dir);
    auto *filename = d->findChild<QLineEdit *>("fileNameEdit");
    require(filename, "file name field");
    filename->setText(name + ".png");
    static_cast<QDialog *>(d)->accept();
    require(tile(0, name), "image imported");
}
void title(QString name, QString detail) {
    click("title");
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
QImage a, b;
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
        click("cut");
        QTimer::singleShot(1250, [] {
            auto overlay = sample("overlay");
            require(overlay.pixelColor(6, 6).green() > 190 && delta(a, overlay, {10, 42, 300, 130}) < 4,
                    "alpha over camera");
            feed("slides");
            QTimer::singleShot(1250, [] {
                require(delta(b, sample("external")) < 4, "external feed stays live");
                click("layout3");
                click("cut");
                click("exit");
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
    click("exit");
    QTimer::singleShot(500, [] {
        require(!window->isVisible() && delta(b, sample("closed")) < 3, "B survives exit");
        openPlate();
        click("cut");
        QTimer::singleShot(1550, verifyC);
    });
}
void fade() {
    require(delta(a, sample("staged")) < 3, "edits leaked to Program");
    click("reset");
    click("layout2");
    click("live");
    widget<QComboBox>("speed")->setCurrentIndex(4);
    before = sound;
    {
        std::lock_guard guard(frameLock);
        fading = true;
    }
    click("fade");
    QTimer::singleShot(500, [] {
        click("layout3");
        for (auto id : {"cut", "fade"}) {
            auto *btn = widget<QPushButton>(id);
            require(!btn->isEnabled(), "busy gate");
            btn->click();
            QMetaObject::invokeMethod(btn, "clicked", Qt::DirectConnection, Q_ARG(bool, false));
        }
    });
    QTimer::singleShot(3550, settle);
}
void live() {
    require(frames > 3, "raw video callback");
    a = sample("A");
    require(a.pixelColor(6, 6).green() < 165, "A camera pixel");
    require(window->grab().save(dir + "/Plate-Live.png"), "Live screenshot");
    click("build");
    click("layer3");
    QTimer::singleShot(500, [] {
        require(window->grab().save(dir + "/Plate-Build.png"), "Build screenshot");
        auto *view = widget<QWidget>("green");
        auto drag = [view](QEvent::Type event, QPoint pos, Qt::MouseButton button) {
            QMouseEvent e(event, pos, view->mapToGlobal(pos), button, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view, &e);
        };
        QPoint here(view->width() * 7 / 8, view->height() / 2);
        drag(QEvent::MouseButtonPress, here, Qt::LeftButton);
        drag(QEvent::MouseMove, here - QPoint(35, 0), Qt::NoButton);
        drag(QEvent::MouseButtonRelease, here - QPoint(35, 0), Qt::LeftButton);
        require(widget<QDoubleSpinBox>("X")->value() < 74, "drag changes Preview geometry");
        click("layer1");
        title("Ari Vega", "Product strategist");
        click("layer0");
        image("Midnight");
        QTimer::singleShot(600, fade);
    });
}
void arrange() {
    enter("addLayer", "Background");
    image("Midnight");
    enter("addLayer", "Camera");
    enter("source", "Main camera");
    enter("addLayer", "Slides");
    enter("source", "Presentation");
    tile(0, "Off")->click();
    enter("saveLayout", "Camera");
    tile(0, "Presentation")->click();
    enter("saveLayout", "Camera + slides");
    tile(1, "Off")->click();
    enter("saveLayout", "Slides");
    tile(1, "Main camera")->click();
    click("right");
    click("layer0");
    click("left");
    enter("saveLayout", "Split screen");
    click("layout0");
    enter("addLayer", "Lower thirds");
    click("hold");
    title("Jonas Ellis", "Design researcher");
    title("Maya Chen", "Creative director");
    enter("addLayer", "Brand");
    click("hold");
    image("Field");
    click("cut");
    click("layout3");
    click("live");
    QTimer::singleShot(1600, live);
}
void switchCollections() {
    openPlate();
    obs_frontend_set_current_scene_collection("Spare");
    QTimer::singleShot(1250, [] {
        require(!window, "previous stack released");
        openPlate();
        require(!widget<QPushButton>("cut")->isEnabled(), "other collection starts empty");
        obs_frontend_set_current_scene_collection("Rehearsal");
        QTimer::singleShot(1900, [] {
            require(delta(sample("returned"), QImage(dir + "/A.png")) < 4, "collection round trip");
            finish();
        });
    });
}
void start() {
    video_scale_info vi{VIDEO_FORMAT_RGBA, 320, 180, VIDEO_RANGE_FULL, VIDEO_CS_709};
    obs_add_raw_video_callback(&vi, video, nullptr);
    audio_convert_info ai{48000, AUDIO_FORMAT_FLOAT_PLANAR, SPEAKERS_STEREO};
    obs_add_raw_audio_callback(0, &ai, testAudio, nullptr);
    if (qEnvironmentVariableIsSet("PLATE_RESTART")) {
        openPlate();
        QTimer::singleShot(1600, [] {
            require(delta(sample("restart"), QImage(dir + "/split.png")) < 4, "Program restored");
            require(tile(3, "Main camera")->accessibleName().contains("Program"), "tally restored");
            click("layout0");
            click("cut");
            click("exit");
            QTimer::singleShot(1400, [] {
                require(delta(sample("recalled"), QImage(dir + "/A.png")) < 4, "camera recalled");
                OBSSourceAutoRelease bank = obs_get_source_by_name("Inputs");
                obs_frontend_set_current_scene(bank);
                QTimer::singleShot(800, [] {
                    OBSSourceAutoRelease src = obs_frontend_get_current_scene();
                    require(qstrcmp(obs_source_get_name(src), "Inputs") == 0, "OBS scene switching");
                    // Return to the original scene for the audio verification.
                    OBSSourceAutoRelease main = obs_get_source_by_name("Rehearsal");
                    obs_frontend_set_current_scene(main);
                    QTimer::singleShot(800, switchCollections);
                });
            });
        });
    } else {
        setup();
        QTimer::singleShot(650, [] {
            openPlate();
            QTimer::singleShot(400, arrange);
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
