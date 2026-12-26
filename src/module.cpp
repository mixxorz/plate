#include "surface.hpp"
#include <QMessageBox>
#include <QPointer>
#include <obs-frontend-api.h>
#include <obs-module.h>

OBS_DECLARE_MODULE()
namespace {
std::unique_ptr<plate::Mixer> mixer;
QPointer<plate::Surface> surface;
QByteArray unavailable;
void clear() {
    delete surface.data();
    mixer.reset();
    unavailable.clear();
}
void open(void *) {
    auto *owner = static_cast<QWidget *>(obs_frontend_get_main_window());
    if (!unavailable.isEmpty()) {
        QMessageBox::warning(owner, "Plate",
                             "Cannot open this version of the stack. Its saved data will be preserved.");
        return;
    }
    if (!mixer) {
        mixer = std::make_unique<plate::Mixer>();
        mixer->initialize();
    }
    if (!surface)
        surface = new plate::Surface(*mixer, owner);
    surface->show();
    surface->raise();
    surface->activateWindow();
}
void save(obs_data_t *data, bool saving, void *) {
    if (saving) {
        if (mixer)
            obs_data_set_string(data, "plate", mixer->state.save().constData());
        else if (!unavailable.isEmpty())
            obs_data_set_string(data, "plate", unavailable.constData());
        return;
    }
    clear();
    QByteArray json = obs_data_get_string(data, "plate");
    if (json.isEmpty())
        return;
    auto next = std::make_unique<plate::Mixer>();
    if (!next->state.load(json)) {
        unavailable = json;
        return;
    }
    next->initialize();
    mixer = std::move(next);
}
void event(enum obs_frontend_event e, void *) {
    if (e == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP || e == OBS_FRONTEND_EVENT_EXIT)
        clear();
}
} // namespace
bool obs_module_load() {
    plate::registerOutput();
    obs_frontend_add_tools_menu_item("Plate", open, nullptr);
    obs_frontend_add_save_callback(save, nullptr);
    obs_frontend_add_event_callback(event, nullptr);
    return true;
}
void obs_module_unload() { clear(); }
