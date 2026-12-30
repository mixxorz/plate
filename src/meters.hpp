#pragma once

#include <QTimer>
#include <map>
#include <memory>
#include <obs.hpp>

class QWidget;

namespace plate {
class Meters {
    struct Input;
    std::map<obs_source_t *, std::unique_ptr<Input>> inputs;
    QTimer timer;

  public:
    Meters();
    ~Meters();
    void begin();
    void bind(obs_source_t *, QWidget *, int column);
    void end();
};
} // namespace plate
