#pragma once
#include "stack.hpp"
#include <QImage>
#include <QObject>
#include <QTimer>
#include <obs.hpp>

namespace plate {
constexpr char outputId[] = "plate_output";
QSize canvas();
bool supported(obs_source_t *);
bool outputActive();
void registerOutput();
bool storeGraphic(const Choice &, const QImage &);
QImage graphicTile(const Choice &);
QImage nameplate(const Choice &);

class Mixer : public QObject {
    QTimer completion;
    QMap<QString, OBSSource> inputs;
    OBSSource transition;
    OBSScene preview, program;
    bool watching = false;
    OBSScene compose(const Layout &, const QStringList &, QStringList &missing);
    OBSSource resolve(const Choice &);

  public:
    Stack state;
    QStringList missing;
    Mixer();
    ~Mixer() override;
    void initialize();
    void refresh();
    void moveFrame(const QString &layer);
    void watch(bool);
    bool take(int duration);
    bool busy() const { return completion.isActive(); }
    obs_source_t *draft() const { return preview ? obs_scene_get_source(preview) : nullptr; }
    obs_source_t *output() const { return transition; }
    const auto &choices() const { return inputs; }
};
} // namespace plate
