#include "meters.hpp"
#include <QPainter>
#include <QPointer>
#include <QWidget>
#include <atomic>
#include <obs-audio-controls.h>

namespace plate {
namespace {
class Strip : public QWidget {
    int bars = 0, level[2]{};
    bool muted = false;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(0, 0, 0, 170));
        for (int i = 0; i < bars; ++i) {
            int x = 1 + i * 4;
            p.fillRect(x, 1, 3, height() - 2, QColor(255, 255, 255, 42));
            auto fill = [&](int pixels, QColor color) {
                int h = qMin(pixels, level[i]);
                p.fillRect(x, height() - 1 - h, 3, h, muted ? QColor(170, 170, 170) : color);
            };
            fill(height() - 2, QColor(248, 73, 73));
            fill((height() - 2) * 51 / 60, QColor(252, 202, 55));
            fill((height() - 2) * 40 / 60, QColor(72, 219, 119));
        }
    }

  public:
    Strip(QWidget *picture, int column) : QWidget(picture) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setObjectName("audioMeter");
        setAccessibleName("Audio input meter");
        move(2 + column * 10, 2);
        resize(5, picture->height() - 4);
    }
    void display(int channels, bool mute, const float *db) {
        bool changed = bars != channels || mute != muted;
        if (bars != channels) {
            bars = channels;
            resize(1 + 4 * bars, height());
        }
        muted = mute;
        for (int i = 0; i < bars; ++i) {
            int pixels = qRound(qBound(0.f, db[i] + 60, 60.f) * (height() - 2) / 60);
            changed |= level[i] != pixels;
            level[i] = pixels;
        }
        if (changed)
            update();
    }
};
} // namespace

// The audio callback only accumulates input peaks. Never activate a source
// or infer what is on Program from its pre-fader signal.
struct Meters::Input {
    OBSSource source;
    obs_volmeter_t *meter = nullptr;
    QList<QPointer<Strip>> views;
    std::atomic<float> peaks[2]{{-60.f}, {-60.f}};
    std::atomic_bool received{false};
    int gaps = 0;
    float previous[2]{-60, -60};
    static void sample(void *data, const float *, const float *, const float *input) {
        auto &self = *static_cast<Input *>(data);
        for (int i = 0; i < MAX_AUDIO_CHANNELS; ++i) {
            auto &peak = self.peaks[i % 2];
            if (input[i] > peak.load(std::memory_order_relaxed))
                peak.store(input[i], std::memory_order_relaxed);
        }
        self.received = true;
    }
    explicit Input(obs_source_t *src) : source(src) {}
    ~Input() { detach(); }
    void detach() {
        if (meter) {
            obs_volmeter_remove_callback(meter, sample, this);
            obs_volmeter_destroy(meter);
            meter = nullptr;
            received = false;
            gaps = 0;
            for (int i = 0; i < 2; ++i) {
                previous[i] = -60;
                peaks[i] = -60;
            }
        }
    }
    void refresh() {
        if (std::none_of(views.cbegin(), views.cend(), [](const auto &v) { return v && v->isVisible(); })) {
            detach();
            return;
        }
        if (!meter) {
            meter = obs_volmeter_create(OBS_FADER_LOG);
            if (!meter || !obs_volmeter_attach_source(meter, source)) {
                detach();
                return;
            }
            obs_volmeter_add_callback(meter, sample, this);
        }
        // Video-driven inputs can deliver several audio blocks together.
        // Bridge gaps up to 250 ms, but honor actual silence immediately.
        if (received.exchange(false))
            gaps = 0;
        else if (gaps < 5)
            ++gaps;
        for (int i = 0; i < 2; ++i) {
            if (!gaps)
                previous[i] = peaks[i].exchange(-60);
            else if (gaps == 5)
                previous[i] = -60;
        }
        int bars = qBound(1, obs_volmeter_get_nr_channels(meter), 2);
        bool muted = obs_source_muted(source);
        for (const auto &view : views)
            if (view && view->isVisible())
                view->display(bars, muted, previous);
    }
};
Meters::Meters() {
    QObject::connect(&timer, &QTimer::timeout, [this] {
        for (auto &input : inputs)
            input.second->refresh();
    });
}
Meters::~Meters() = default;
void Meters::begin() {
    for (auto &input : inputs)
        input.second->views.clear();
}
void Meters::bind(obs_source_t *src, QWidget *picture, int column) {
    if (!src || !(obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO))
        return;
    auto &input = inputs[src];
    if (!input)
        input = std::make_unique<Input>(src);
    input->views << new Strip(picture, column);
}
void Meters::end() {
    for (auto it = inputs.begin(); it != inputs.end();)
        it = it->second->views.isEmpty() ? inputs.erase(it) : std::next(it);
    if (inputs.empty())
        timer.stop();
    else if (!timer.isActive())
        timer.start(50);
}
} // namespace plate
