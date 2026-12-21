#include "AudioDialog.hpp"

#include <QFormLayout>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <thread>

namespace freestudio::app {

namespace {
QString kindName(io::BackendKind k)
{
    switch (k) {
    case io::BackendKind::Auto: return "Automatic (recommended)";
    case io::BackendKind::PipeWire: return "PipeWire";
    case io::BackendKind::Jack: return "JACK";
    case io::BackendKind::Alsa: return "ALSA (straight to the card)";
    case io::BackendKind::Dummy: return "No sound";
    }
    return {};
}
} // namespace

AudioDialog::AudioDialog(Studio& studio, QWidget* parent) : QDialog(parent), s_(studio), config_(studio.audio().wantedConfig())
{
    setWindowTitle("Audio settings");
    setMinimumWidth(460);
    auto* box = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    form->setSpacing(10);
    box->addLayout(form);
    driver_ = new QComboBox;
    output_ = new QComboBox;
    input_ = new QComboBox;
    rate_ = new QComboBox;
    buffer_ = new QComboBox;
    master_ = new QComboBox;
    threads_ = new QComboBox;
    inputs_ = new QLineEdit;
    for (auto* c : {output_, input_})
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);

    driver_->addItem(kindName(io::BackendKind::Auto), static_cast<int>(io::BackendKind::Auto));
    for (const auto k : io::compiledBackends())
        if (k != io::BackendKind::Auto)
            driver_->addItem(kindName(k), static_cast<int>(k));
    driver_->setCurrentIndex(std::max(0, driver_->findData(static_cast<int>(config_.backend))));
    for (const double r : io::commonSampleRates())
        rate_->addItem(QString("%1 kHz").arg(r / 1000), r);
    rate_->setCurrentIndex(std::max(0, rate_->findData(config_.sampleRate)));
    for (const auto b : io::commonBufferSizes())
        buffer_->addItem(QString("%1 samples").arg(b), b);
    buffer_->setCurrentIndex(std::max(0, buffer_->findData(config_.bufferSize)));
    const int automatic = engine::WorkerPool::automaticThreads();
    const int cores = std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1, engine::WorkerPool::kMaxThreads);
    threads_->addItem(automatic == 1 ? QString("Automatic (1)") : QString("Automatic (%1 of %2)").arg(automatic).arg(cores), 0u);
    threads_->addItem("1, no multithreading", 1u);
    for (int t = 2; t <= std::max(cores, static_cast<int>(config_.threads)); ++t)
        threads_->addItem(QString::number(t), static_cast<unsigned>(t));
    threads_->setCurrentIndex(std::max(0, threads_->findData(config_.threads)));
    QStringList in;
    for (const auto c : config_.inputChannels)
        in << QString::number(c + 1);
    inputs_->setText(in.join(","));
    inputs_->setPlaceholderText("none, or for example 1,2 for a turntable");

    form->addRow("Driver", driver_);
    form->addRow("Output", output_);
    form->addRow("Main outputs", master_);
    form->addRow("Input", input_);
    form->addRow("Input channels", inputs_);
    form->addRow("Sample rate", rate_);
    form->addRow("Buffer", buffer_);
    form->addRow("CPU threads", threads_);
    status_ = new QLabel;
    status_->setWordWrap(true);
    box->addWidget(status_);
    auto* row = new QHBoxLayout;
    auto* apply = new QPushButton("Apply");
    apply->setDefault(true);
    auto* close = new QPushButton("Close");
    row->addStretch(1);
    row->addWidget(apply);
    row->addWidget(close);
    box->addLayout(row);

    connect(driver_, &QComboBox::currentIndexChanged, this, &AudioDialog::fillDevices);
    connect(apply, &QPushButton::clicked, this, &AudioDialog::applySettings);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &AudioDialog::showStatus);
    timer->start(500);
    fillDevices();
    showStatus();
}

void AudioDialog::fillDevices()
{
    devices_ = s_.audio().devices(static_cast<io::BackendKind>(driver_->currentData().toInt()));
    output_->clear();
    input_->clear();
    output_->addItem("System default", QString());
    input_->addItem("System default", QString());
    std::uint32_t channels = 2;
    for (const auto& d : devices_) {
        const auto name = qs(d.name) + (d.busy ? " (in use by another program)" : "");
        if (d.maxOutputs > 0)
            output_->addItem(name, qs(d.id));
        if (d.maxInputs > 0)
            input_->addItem(name, qs(d.id));
        channels = std::max(channels, d.maxOutputs);
    }
    output_->setCurrentIndex(std::max(0, output_->findData(qs(config_.outputDevice))));
    input_->setCurrentIndex(std::max(0, input_->findData(qs(config_.inputDevice))));
    channels = std::max(std::min(channels, 32u), config_.outputChannelCount());
    master_->clear();
    for (std::uint32_t c = 0; c + 1 < channels; c += 2)
        master_->addItem(QString("%1 and %2").arg(c + 1).arg(c + 2), c);
    if (master_->findData(config_.masterLeft) < 0)   // a pair set by hand in audio.conf
        master_->addItem(QString("%1 and %2").arg(config_.masterLeft + 1).arg(config_.masterRight + 1), config_.masterLeft);
    master_->setCurrentIndex(master_->findData(config_.masterLeft));
}

void AudioDialog::applySettings()
{
    const auto text = inputs_->text().trimmed();
    const auto channels = text.isEmpty() ? std::optional(std::vector<std::uint32_t>{}) : io::parseChannelList(text.toStdString());
    if (!channels) {
        inputs_->selectAll();
        inputs_->setFocus();
        Q_EMIT s_.message("Write the input channels as numbers, for example 1,2");
        return;
    }
    config_.backend = static_cast<io::BackendKind>(driver_->currentData().toInt());
    config_.outputDevice = output_->currentData().toString().toStdString();
    config_.inputDevice = input_->currentData().toString().toStdString();
    config_.sampleRate = rate_->currentData().toDouble();
    config_.bufferSize = buffer_->currentData().toUInt();
    config_.inputChannels = *channels;
    config_.threads = threads_->currentData().toUInt();
    if (const auto left = master_->currentData().toUInt(); left != config_.masterLeft) {
        config_.masterLeft = left;
        config_.masterRight = left + 1;
    }
    s_.openAudio(config_, true);
    showStatus();
}

void AudioDialog::showStatus()
{
    auto& a = s_.audio();
    if (!a.running()) {
        status_->setText("Audio is off. " + qs(a.lastError()));
        return;
    }
    if (a.activeBackend() == io::BackendKind::Dummy) {
        status_->setText("No sound card is in use, so you will not hear anything. " + qs(a.lastError()));
        return;
    }
    const auto c = a.actualConfig();
    const auto l = a.latency();
    const auto& pool = s_.node().workers();
    const QString threads = pool.usableThreads() == pool.threads()
                                ? QString(" Mixer threads: %1.").arg(pool.threads())
                                : QString(" Mixer threads: %1 of %2, the others got no real-time priority.")
                                      .arg(pool.usableThreads()).arg(pool.threads());
    status_->setText(QString("Running on %1 at %2 kHz with %3 samples. Output delay %4 ms, there and back %5 ms. Dropouts: %6.%7")
                         .arg(kindName(a.activeBackend())).arg(c.sampleRate / 1000).arg(c.bufferSize)
                         .arg(l.outputMs(), 0, 'f', 1).arg(l.roundTripMs(), 0, 'f', 1).arg(a.xruns())
                         .arg(a.realtime() ? "" : " Your user has no real-time priority, so small buffers may crackle.") + threads);
}

} // namespace freestudio::app
