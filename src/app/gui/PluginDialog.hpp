#pragma once

#include "Studio.hpp"

namespace freestudio::app {

/// A window with a slider for each control of a running plugin. `id` is its channel or effect slot.
void showPluginControls(Studio& studio, const std::string& id, const QString& name, QWidget* parent);

} // namespace freestudio::app
