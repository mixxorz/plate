#include "activation.hpp"
#include <QApplication>
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVersionNumber>
#include <obs-frontend-api.h>
#include <obs.hpp>

namespace plate {
bool confirm(QWidget *parent, QString title, QString text, QString proceed) {
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::Cancel, parent);
    auto *yes = box.addButton(proceed, QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == yes;
}

// OBS 31–33 keep both flags in OBSBasic, save them at shutdown and create
// the translated actions afresh for each invocation. Use those handlers
// without accessing private OBS symbols or writing stale preferences.
void StudioOptions::watch(QAction *action, QWidget *window) {
    mode = action;
    main = window;
    qApp->installEventFilter(this);
}
bool StudioOptions::apply() {
    if (!main || !mode)
        return false;
    for (auto *bar : main->findChildren<QSlider *>()) {
        if (bar->property("class") != "slider-tbar" && bar->maximum() != 1023)
            continue;
        auto *parent = bar->parentWidget();
        for (auto *b : parent->findChildren<QPushButton *>(QString(), Qt::FindDirectChildrenOnly)) {
            if (b->property("class") != "icon-dots-vert" && b->property("themeID") != "menuIconSmall")
                continue;
            if (!b->isEnabled())
                continue;
            configuring = true;
            applied = false;
            b->click();
            configuring = false;
            return applied;
        }
    }
    return false;
}
void StudioOptions::stop() {
    qApp->removeEventFilter(this);
    mode = nullptr;
}
bool StudioOptions::eventFilter(QObject *obj, QEvent *e) {
    if (e->type() != QEvent::Show || !mode || !mode->isChecked())
        return false;
    auto *menu = qobject_cast<QMenu *>(obj);
    if (!menu || menu->parentWidget() != main)
        return false;
    const auto actions = menu->actions();
    if (actions.size() != 3 ||
        actions[0]->text() != obs_frontend_get_locale_string("QuickTransitions.DuplicateScene") ||
        actions[1]->text() != obs_frontend_get_locale_string("QuickTransitions.EditProperties") ||
        actions[2]->text() != obs_frontend_get_locale_string("QuickTransitions.SwapScenes")) {
        if (configuring)
            QTimer::singleShot(0, menu, &QMenu::close);
        return false;
    }
    if (configuring) {
        menu->setAttribute(Qt::WA_DontShowOnScreen);
        QTimer::singleShot(0, menu, [this, menu, actions] {
            menu->close();
            if (!mode || !mode->isChecked())
                return;
            auto *scene = actions[0], *copies = actions[1];
            // Avoid producing a private copy even briefly when both settings are wrong.
            if (copies->isChecked()) {
                copies->setEnabled(true);
                copies->trigger();
            }
            if (!scene->isChecked())
                scene->trigger();
            applied = scene->isChecked() && !copies->isChecked();
        });
        return false;
    }
    // The original action would update Program before a triggered() observer
    // could veto it. Only substitute actions in this temporary menu.
    for (int i = 0; i < 2; ++i) {
        auto *original = actions[i];
        if (original->isChecked() != (i == 0))
            continue;
        auto *gate = new QAction(original->text(), menu);
        gate->setToolTip(original->toolTip());
        gate->setCheckable(true);
        gate->setChecked(original->isChecked());
        gate->setEnabled(original->isEnabled());
        menu->insertAction(original, gate);
        menu->removeAction(original);
        connect(gate, &QAction::triggered, this, [this, original, i] {
            if (!confirm(main, original->text(),
                         i == 0 ? "Duplicate Scene is required for Plate Mode. Turning off Duplicate Scene "
                                  "will disable Plate Mode."
                                : "Duplicate Sources must be disabled for Plate Mode. Turning on Duplicate "
                                  "Sources will disable Plate Mode."))
                return;
            if (!mode)
                return;
            mode->setChecked(false);
            original->trigger();
        });
    }
    return false;
}

static void checkUpdate(QWidget *parent, QObject *owner) {
    auto *net = new QNetworkAccessManager(owner);
    QNetworkRequest request(QUrl("https://api.github.com/repos/mixxorz/plate/releases/latest"));
    request.setRawHeader("User-Agent", "Plate/" PLATE_VERSION);
    request.setTransferTimeout(10000);
    auto *reply = net->get(request);
    QObject::connect(reply, &QNetworkReply::finished, parent, [=] {
        net->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto release = QJsonDocument::fromJson(reply->readAll()).object();
        const QString title = "Check for updates";
        if (status != 404 && (reply->error() || release.isEmpty())) {
            blog(LOG_WARNING, "[Plate 11] Release lookup HTTP %d: %s", status,
                 qPrintable(reply->errorString()));
            QMessageBox::warning(parent, title, "Could not check for updates. Error code: 11.");
            return;
        }
        auto tag = release["tag_name"].toString();
        if (tag.startsWith("v"))
            tag.remove(0, 1);
#ifdef Q_OS_MACOS
        const QString installer = "plate-macos.pkg";
#elif defined(Q_OS_WIN)
        const QString installer = "plate-windows-x64-setup.exe";
#else
        const QString installer;
#endif
        if (!installer.isEmpty() &&
            QVersionNumber::fromString(tag) > QVersionNumber::fromString(PLATE_VERSION) &&
            !release["draft"].toBool() && !release["prerelease"].toBool()) {
            for (auto a : release["assets"].toArray()) {
                auto asset = a.toObject();
                QUrl url(asset["browser_download_url"].toString());
                if (asset["name"].toString() != installer || url.scheme() != "https" ||
                    url.host() != "github.com" ||
                    url.path() != "/mixxorz/plate/releases/download/" + release["tag_name"].toString() + "/" +
                                      installer)
                    continue;
                if (confirm(parent, title, "Plate " + tag + " is available.", "Download") &&
                    !QDesktopServices::openUrl(url)) {
                    blog(LOG_WARNING, "[Plate 12] Cannot open installer URL for %s", qPrintable(tag));
                    QMessageBox::warning(parent, title, "Could not open the download. Error code: 12.");
                }
                return;
            }
        }
        QMessageBox::information(parent, title, "No compatible update available.");
    });
}
bool recover(QWidget *main, const QByteArray &data, QObject *owner) {
    QMessageBox box(QMessageBox::Warning, "Recover Plate",
                    "Could not read the saved Plate configuration. Update Plate or reset its configuration "
                    "for this scene collection.",
                    QMessageBox::Cancel, main);
    auto *check = box.addButton("Check for updates", QMessageBox::ActionRole);
    auto *reset = box.addButton("Reset Plate", QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() == check)
        checkUpdate(main, owner);
    if (box.clickedButton() != reset ||
        !confirm(main, "Reset Plate",
                 "Remove Plate scenes, layers, tiles and layouts from this scene collection?", "Reset Plate"))
        return false;
    const auto config = QJsonDocument::fromJson(data).object();
    QList<OBSSource> owned;
    OBSSourceAutoRelease pg = obs_frontend_get_current_scene(), pv = obs_frontend_get_current_preview_scene();
    for (auto key : {"sceneA", "sceneB"}) {
        auto id = config[key].toString();
        if (id.isEmpty())
            continue;
        OBSSourceAutoRelease src = obs_get_source_by_uuid(id.toUtf8());
        if (!src || !obs_scene_from_source(src))
            continue;
        OBSDataAutoRelease settings = obs_source_get_private_settings(src);
        if (id != obs_data_get_string(settings, "plate_bank"))
            continue;
        if (obs_source_active(src) || src.Get() == pg.Get() || src.Get() == pv.Get()) {
            blog(LOG_WARNING, "[Plate 10] Cannot reset active bank %s", qPrintable(id));
            QMessageBox::warning(main, "Reset Plate", "Switch away from Plate scenes first. Error code: 10.");
            return false;
        }
        owned.append(OBSSource(src.Get()));
    }
    // Removing a scene also prunes every item that references it. Check
    // the entire set before deleting either scene, including hidden groups.
    QList<OBSSource> scenes;
    obs_enum_scenes(
        [](void *data, obs_source_t *s) {
            static_cast<QList<OBSSource> *>(data)->append(OBSSource(s));
            return true;
        },
        &scenes);
    for (const auto &scene : scenes) {
        if (owned.contains(scene))
            continue;
        struct Check {
            const QList<OBSSource> &banks;
            bool used;
        } check{owned, false};
        obs_source_enum_full_tree(
            scene,
            [](obs_source_t *, obs_source_t *child, void *data) {
                auto &test = *static_cast<Check *>(data);
                for (const auto &bank : test.banks)
                    if (child == bank.Get())
                        test.used = true;
            },
            &check);
        if (check.used) {
            blog(LOG_WARNING, "[Plate 14] Scene %s references a managed scene", obs_source_get_uuid(scene));
            QMessageBox::warning(main, "Reset Plate", "Another scene uses a Plate scene. Error code: 14.");
            return false;
        }
    }
    for (auto &scene : owned)
        obs_source_remove(scene);
    return true;
}
} // namespace plate
