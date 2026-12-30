#pragma once
#include "stack.hpp"
#include <QSet>
#include <QTransform>
#include <functional>
#include <obs.hpp>
namespace plate {
QSize canvas();
bool supported(obs_source_t *);
inline bool hasVideo(obs_source_t *src) {
    return src && (obs_source_get_output_flags(src) & OBS_SOURCE_VIDEO);
}
bool supportedType(const char *);
void registerVideo();
struct Routing {
    int program = -1, preview = -1;
    bool studio = false, busy = true, duplicate = false, copies = false;
    bool operator==(const Routing &r) const {
        return program == r.program && preview == r.preview && studio == r.studio && busy == r.busy &&
               duplicate == r.duplicate && copies == r.copies;
    }
};
struct Placement {
    QTransform matrix;
    QRectF pixels;
};
class Mixer {
    QMap<QString, OBSSource> inputs, visuals;
    OBSSceneAutoRelease importedFrames;
    QList<OBSWeakSource> transitions;
    OBSWeakSource manualFrom, manualTo;
    QMap<QString, QString> programInputs;
    QList<OBSSceneItem> temporaryLocks;
    void unlock();
    bool following = false, resuming = false, awaitingStop = false;
    OBSSource scene(int) const;
    int identify(obs_source_t *) const;
    void resolveInputs(bool create = true);
    void write(int, const Bus &, const QStringList &);
    void mirrorNative(int, obs_source_t *, bool missingOnly = false);
    bool offAir() const;
    bool read(obs_source_t *, Bus &, bool);
    void watchTransitions();
    static void starting(void *, calldata_t *);
    void lock(int);

  public:
    Stack state;
    QString error, warning, conflict, nativeWarning, missingNative;
    void restoreNative();
    Routing route;
    ~Mixer();
    void initialize();
    void tbarMoved();
    void transitionStopped() {
        awaitingStop = false;
        manualFrom = nullptr;
        manualTo = nullptr;
    }
    bool sync();
    bool ready() const;
    bool editable() const;
    void setup();
    bool stage(const std::function<void(Stack &)> &);
    OBSSceneItem item(const QString &) const;
    Placement placement(const QString &, QSize) const;
    void select(const QString &);
    const auto &choices() const { return inputs; }
};
} // namespace plate
