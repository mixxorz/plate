#pragma once
#include "mixer.hpp"
#include <mutex>

namespace plate {
struct Frames {
    QImage preview, program;
    QMap<QString, QImage> thumbnails;
};
// One downscaled texture for both monitors plus one rotating strip of thumbnails.
// Only the graphics thread touches GS resources while the callback is installed.
class Monitor {
    struct Tile {
        QString key;
        OBSSource source;
    };
    struct Feed {
        OBSSource preview, program;
        QList<Tile> tiles;
    };
    std::mutex mutex;
    Feed feed;
    Frames pending;
    gs_texrender_t *target = nullptr;
    gs_stagesurf_t *stage = nullptr;
    uint64_t last = 0;
    int offset = 0;
    QStringList keys;
    bool staged = false;
    static void draw(void *, uint32_t, uint32_t);
    void render();
    void read();

  public:
    Monitor();
    ~Monitor();
    void update(const Mixer &);
    Frames poll();
};
} // namespace plate
