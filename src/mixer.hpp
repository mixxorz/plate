#pragma once
#include "stack.hpp"
#include <QImage>
#include <functional>
#include <obs.hpp>

namespace plate {
QSize canvas();
bool supported(obs_source_t *);
void registerOutput();
bool storeGraphic(const Choice &, const QImage &);
QImage graphicTile(const Choice &);
QImage nameplate(const Choice &);

struct Routing {
    int program = -1, preview = -1;
    bool studio = false, busy = true;
    bool operator==(const Routing &r) const {
        return program == r.program && preview == r.preview && studio == r.studio && busy == r.busy;
    }
};

class Mixer {
    QMap<QString, OBSSource> inputs;
    OBSScene buses[2];
    void compose(int, const Layout &, const QStringList &);
    OBSSource resolve(const Choice &);
    void resolveInputs();
    OBSSource scene(int index) const;

  public:
    Stack state;
    QString error, warning;
    Routing route;
    ~Mixer();
    void initialize();
    bool sync();
    bool ready() const;
    void setup();
    bool stage(const std::function<void(Stack &)> &);
    const auto &choices() const { return inputs; }
};
} // namespace plate
