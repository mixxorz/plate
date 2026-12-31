#pragma once
#include <QAction>
#include <QPointer>
#include <QWidget>

namespace plate {
bool confirm(QWidget *parent, QString title, QString text, QString proceed = "Continue");
bool recover(QWidget *, const QByteArray &, QObject *);

class StudioOptions final : public QObject {
    QPointer<QAction> mode;
    QPointer<QWidget> main;
    bool configuring = false, applied = false;
    bool eventFilter(QObject *, QEvent *) override;

  public:
    void watch(QAction *, QWidget *);
    bool apply();
    void stop();
};
} // namespace plate
