#include "monitor.hpp"
#include <util/platform.h>
namespace plate {
namespace {
constexpr int width = 576, height = 324, tileW = 144, tileH = 81, count = 8;
constexpr int atlasW = width * 2, atlasH = height + tileH;
void cell(obs_source_t *src, int x, int y, int w, int h) {
    if (!src || obs_source_removed(src))
        return;
    const int sw = obs_source_get_width(src), sh = obs_source_get_height(src);
    if (sw <= 0 || sh <= 0)
        return;
    const double scale = qMin(double(w) / sw, double(h) / sh);
    const int cw = qMax(1, qRound(sw * scale)), ch = qMax(1, qRound(sh * scale));
    gs_set_viewport(x + (w - cw) / 2, y + (h - ch) / 2, cw, ch);
    gs_ortho(0, float(sw), 0, float(sh), -100, 100);
    obs_source_video_render(src);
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
    next.preview = m.draft();
    next.program = m.output();
    for (const auto &l : m.state.layers)
        for (const auto &c : l.choices) {
            if (c.source.isEmpty())
                continue;
            auto source = m.choices().value(c.id);
            if (source)
                next.tiles.append(Tile{c.id, source});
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
    QImage atlas(pixels, atlasW, atlasH, stride, QImage::Format_RGBA8888);
    auto a = atlas.copy(0, 0, width, height);
    auto b = atlas.copy(width, 0, width, height);
    QMap<QString, QImage> tiles;
    for (int i = 0; i < keys.size(); ++i)
        tiles[keys[i]] = atlas.copy(i * tileW, height, tileW, tileH);
    gs_stagesurface_unmap(stage);
    std::lock_guard guard(mutex);
    pending.preview = a;
    pending.program = b;
    pending.thumbnails.insert(tiles);
}
void Monitor::render() {
    if (staged) {
        read();
        staged = false;
    }
    const auto now = os_gettime_ns();
    if (now - last < 100000000)
        return;
    last = now;
    Feed f;
    {
        std::lock_guard guard(mutex);
        f = feed;
    }
    if (!f.preview)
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
    vec4_set(&bg, 0, 0, 0, 1);
    gs_clear(GS_CLEAR_COLOR, &bg, 0, 0);
    gs_blend_state_push();
    gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
    cell(f.preview, 0, 0, width, height);
    cell(f.program, width, 0, width, height);
    keys.clear();
    for (int i = 0; i < count && i < f.tiles.size(); ++i) {
        offset %= int(f.tiles.size());
        auto &t = f.tiles.at(offset++);
        keys.append(t.key);
        cell(t.source, i * tileW, height, tileW, tileH);
    }
    gs_blend_state_pop();
    gs_texrender_end(target);
    gs_stage_texture(stage, gs_texrender_get_texture(target));
    staged = true;
}
} // namespace plate
