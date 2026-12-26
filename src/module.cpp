#include "surface.hpp"
#include <obs-frontend-api.h>
#include <obs-module.h>

OBS_DECLARE_MODULE()
namespace {
std::unique_ptr<plate::Surface> docks;
void save(obs_data_t *data, bool saving, void *) {
    if (!docks)
        return;
    if (saving) {
        auto json = docks->save();
        if (!json.isEmpty())
            obs_data_set_string(data, "plate", json.constData());
    } else
        docks->load(obs_data_get_string(data, "plate"));
}
void event(enum obs_frontend_event e, void *) {
    if (e == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP && docks)
        docks->clear();
    if ((e == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED || e == OBS_FRONTEND_EVENT_FINISHED_LOADING) &&
        docks)
        docks->ensureLoaded();
    if (e == OBS_FRONTEND_EVENT_EXIT)
        docks.reset();
}
} // namespace
bool obs_module_load() {
    plate::registerOutput();
    docks = std::make_unique<plate::Surface>();
    obs_frontend_add_save_callback(save, nullptr);
    obs_frontend_add_event_callback(event, nullptr);
    return true;
}
void obs_module_unload() { docks.reset(); }
