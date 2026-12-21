#include "PluginDialog.hpp"

#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace freestudio::app {

void showPluginControls(Studio& s, const std::string& id, const QString& name, QWidget* parent)
{
    const auto plugin = s.plugin(id);
    if (!plugin) {
        Q_EMIT s.message(name + " is not running.");
        return;
    }
    std::string error;
    const auto params = plugin->parameters(error);
    auto* d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(name);
    d->resize(420, std::min(520, 90 + static_cast<int>(params.size()) * 34));
    auto* outer = new QVBoxLayout(d);
    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    auto* inner = new QWidget;
    auto* form = new QFormLayout(inner);
    if (params.empty())
        form->addRow(new QLabel(error.empty() ? "This plugin has no controls." : qs(error)));
    for (const auto& prm : params) {
        auto* row = new QWidget;
        auto* line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        auto* slider = new QSlider(Qt::Horizontal);
        auto* value = new QLabel;
        value->setFixedWidth(70);
        const double lo = prm.minValue, hi = prm.maxValue > prm.minValue ? prm.maxValue : prm.minValue + 1;
        const int steps = prm.stepped ? std::clamp(static_cast<int>(hi - lo), 1, 10000) : 1000;
        slider->setRange(0, steps);
        const double now = plugin->parameterValue(prm.id).value_or(prm.defaultValue);
        slider->setValue(static_cast<int>(std::lround((now - lo) / (hi - lo) * steps)));
        value->setText(QString::number(now, 'g', 4));
        QObject::connect(slider, &QSlider::valueChanged, d, [=, id = prm.id](int v) {
            const double x = lo + (hi - lo) * v / steps;
            plugin->setParameter(id, x);
            value->setText(QString::number(x, 'g', 4));
        });
        line->addWidget(slider, 1);
        line->addWidget(value);
        form->addRow(qs(prm.name), row);
    }
    area->setWidget(inner);
    outer->addWidget(area);
    d->show();
}

} // namespace freestudio::app
