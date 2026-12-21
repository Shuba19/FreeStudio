#pragma once

#include "Studio.hpp"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>

namespace freestudio::app {

/// Driver, device, sample rate, buffer and channel choices. Changes apply with one button and
/// the dialog stays open, so different settings can be tried while the beat plays.
class AudioDialog final : public QDialog {
    Q_OBJECT
public:
    explicit AudioDialog(Studio& studio, QWidget* parent = nullptr);

private:
    void fillDevices();
    void showStatus();
    void applySettings();

    Studio& s_;
    io::AudioConfig config_;
    std::vector<io::DeviceInfo> devices_;
    QComboBox *driver_, *output_, *input_, *rate_, *buffer_, *master_, *threads_;
    QLineEdit* inputs_;
    QLabel* status_;
};

} // namespace freestudio::app
