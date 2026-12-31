#include "monitor.hpp"
#include <QSet>
#include <util/platform.h>
namespace plate {
namespace {
constexpr int tileW = 144, tileH = 81, count = 8;
constexpr int atlasW = tileW * count, atlasH = tileH;
QSize cell(obs_source_t *src, int x, int y, int w, int h) {
    if (!src || obs_source_removed(src))
        return {};
    const int sw = obs_source_get_width(src), sh = obs_source_get_height(src);
    if (sw <= 0 || sh <= 0)
        return {};
    // Sample the whole input. The UI fits or crops it using its original dimensions.
    gs_set_viewport(x, y, w, h);
    gs_ortho(0, float(sw), 0, float(sh), -100, 100);
    obs_source_video_render(src);
    return {sw, sh};
}
} // namespace
Monitor::Monitor() { obs_add_main_render_callback(draw, this); }
Monitor::~Monitor() {
    obs_remove_main_render_callback(draw, this);
    obs_enter_graphics();
    if (stage)
        gs_stagesurface_destroy(stage);
    if (target)
        gs_texrender_destroy(target);
    obs_leave_graphics();
}
void Monitor::update(const Mixer &m) {
    Feed next;
    QSet<QString> seen;
    for (const auto &l : m.state.layers) {
        if (l.collapsed)
            continue;
        for (const auto &id : l.removed.keys()) {
            auto item = m.item(id);
            auto *src = item ? obs_sceneitem_get_source(item) : nullptr;
            if (!hasVideo(src))
                continue;
            QString key = obs_source_get_uuid(src);
            if (!seen.contains(key)) {
                seen.insert(key);
                next.tiles.append(Tile{key, OBSSource(src)});
            }
        }
        for (const auto &c : l.choices) {
            const auto key = c.source;
            if (seen.contains(key))
                continue;
            auto source = m.choices().value(c.id);
            if (hasVideo(source)) {
                seen.insert(key);
                next.tiles.append(Tile{key, source});
            }
        }
    }
    std::lock_guard guard(mutex);
    feed = next;
}
Frames Monitor::poll() {
    std::lock_guard guard(mutex);
    Frames frames;
    std::swap(frames, pending);
    return frames;
}
void Monitor::draw(void *data, uint32_t, uint32_t) { static_cast<Monitor *>(data)->render(); }
void Monitor::read() {
    uint8_t *pixels;
    uint32_t stride;
    if (!gs_stagesurface_map(stage, &pixels, &stride))
        return;
    QImage atlas(pixels, atlasW, atlasH, stride, QImage::Format_RGBA8888_Premultiplied);
    Frames tiles;
    for (int i = 0; i < keys.size(); ++i)
        tiles[keys[i]] = {atlas.copy(i * tileW, 0, tileW, tileH), dimensions[i]};
    gs_stagesurface_unmap(stage);
    std::lock_guard guard(mutex);
    pending.insert(tiles);
}
void Monitor::render() {
    if (staged) {
        read();
        staged = false;
    }
    const auto now = os_gettime_ns();
    if (now - last < 200000000)
        return;
    last = now;
    Feed f;
    {
        std::lock_guard guard(mutex);
        f = feed;
    }
    if (f.tiles.isEmpty())
        return;
    if (!target)
        target = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!stage)
        stage = gs_stagesurface_create(atlasW, atlasH, GS_RGBA);
    if (!target || !stage)
        return;
    gs_texrender_reset(target);
    if (!gs_texrender_begin(target, atlasW, atlasH))
        return;
    vec4 bg;
    vec4_set(&bg, 0, 0, 0, 0);
    gs_clear(GS_CLEAR_COLOR, &bg, 0, 0);
    gs_blend_state_push();
    gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
    keys.clear();
    dimensions.clear();
    for (int i = 0; i < count && i < f.tiles.size(); ++i) {
        offset %= int(f.tiles.size());
        auto &t = f.tiles.at(offset++);
        keys.append(t.key);
        dimensions.append(cell(t.source, i * tileW, 0, tileW, tileH));
    }
    gs_blend_state_pop();
    gs_texrender_end(target);
    gs_stage_texture(stage, gs_texrender_get_texture(target));
    staged = true;
}
} // namespace plate
