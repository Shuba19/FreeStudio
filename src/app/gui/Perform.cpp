#include "Perform.hpp"

#include "freestudio/vinyl/TimecodeFormat.hpp"

#include <QConicalGradient>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace freestudio::app {

// ------------------------------------------------------------------ pads

PadsView::PadsView(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setMinimumSize(250, 290);
    connect(&s_, &Studio::tick, this, &PadsView::refresh);
    connect(&s_, &Studio::projectChanged, this, &Surface::update);
    connect(&s_, &Studio::transportChanged, this, &Surface::update);
}

void PadsView::refresh()
{
    const auto now = s_.node().padStatus();
    bool dirty = now.active != status_.active || now.bank != status_.bank || now.noteRepeat != status_.noteRepeat ||
                 now.sixteenLevels != status_.sixteenLevels;
    status_ = now;
    for (std::size_t i = 0; i < seen_.size(); ++i) {
        const auto h = s_.node().hits(static_cast<int>(i));
        if (h != seen_[i] && static_cast<int>(i / 16) == status_.bank)
            glow_[i % 16] = 1.0f;
        seen_[i] = h;
    }
    for (auto& g : glow_)
        if (g > 0) {
            g = g < 0.03f ? 0.0f : g * 0.74f;
            dirty = true;
        }
    if (dirty)
        update();
}

void PadsView::paint(QPainter& p)
{
    const auto& t = theme();
    const double m = 12;
    // Keep pads square-ish in a wide or tall panel.
    const double w = std::min<double>(width() - 2 * m, (height() - 92) * 1.25), left = (width() - w) / 2;
    p.setFont(t.ui(11, QFont::Bold));
    for (int b = 0; b < 4; ++b) {
        const double bw = (w - 12) / 4;
        button(p, QRectF(left + b * (bw + 4), 10, bw, 24), QString(QChar('A' + b)), status_.bank == b, [this, b] { s_.node().setPadBank(b); },
               QString("Pad bank %1").arg(QChar('A' + b)), ButtonLook::Plain, Icon::None, mix(t.accent2, t.bg0, 0.25));
    }
    const double gap = 8, top = 42, cw = (w - 3 * gap) / 4;
    const double ch = std::clamp((height() - top - 44 - 3 * gap) / 4, 34.0, cw);
    for (int pad = 0; pad < 16; ++pad) {
        const int column = pad % 4, row = 3 - pad / 4;
        const QRectF r(left + column * (cw + gap), top + row * (ch + gap), cw, ch);
        const auto index = static_cast<std::size_t>(status_.bank * 16 + pad);
        const bool used = index < s_.project().channels.size();
        const QColor color = used ? rgb(s_.project().channels[index].color) : t.line2;
        const double glow = std::max<double>(static_cast<double>(glow_[static_cast<std::size_t>(pad)]), (status_.active >> pad & 1) ? 0.85 : 0.0);
        QLinearGradient g(r.topLeft(), r.bottomLeft());
        g.setColorAt(0, mix(mix(t.bg3, t.text, 0.04), color, glow * 0.95));
        g.setColorAt(1, mix(t.bg2, color, glow * 0.7));
        if (glow > 0.05) {
            p.setPen(QPen(withAlpha(color, 0.35 * glow), 5));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r, 9, 9);
        }
        p.setPen(QPen(mix(t.line2, color, glow), 1));
        p.setBrush(g);
        p.drawRoundedRect(r, 9, 9);
        p.setPen(glow > 0.45 ? QColor(10, 12, 16) : used ? t.text : t.dim);
        p.setFont(t.ui(10, QFont::DemiBold));
        p.drawText(r.adjusted(7, 5, -4, 0), Qt::AlignTop | Qt::AlignLeft,
                   used ? p.fontMetrics().elidedText(qs(s_.project().channels[index].name), Qt::ElideRight, static_cast<int>(cw) - 10) : QString("empty"));
        p.setFont(t.digits(9));
        p.setPen(glow > 0.45 ? QColor(10, 12, 16) : t.dim);
        p.drawText(r.adjusted(0, 0, -7, -5), Qt::AlignBottom | Qt::AlignRight, QString::number(pad + 1));
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(color, used ? 0.9 : 0.4));
        p.drawRoundedRect(QRectF(r.left() + 7, r.bottom() - 9, 20, 3), 1.5, 1.5);
        auto& z = zone(r, used ? QString("Hit higher on the pad for a harder hit") : QString("Add a channel to the rack to fill this pad"));
        z.cursor = Qt::PointingHandCursor;
        z.press = [this, pad, r](const QMouseEvent& e) {
            const double v = 1.0 - 0.65 * std::clamp((e.position().y() - r.top()) / r.height(), 0.0, 1.0);
            s_.node().padPress(pad, static_cast<float>(v));
        };
        z.release = [this, pad](const QMouseEvent&) { s_.node().padRelease(pad); };
    }
    const double y = top + 4 * ch + 3 * gap + 10;
    const auto rate = QString::fromUtf8(midi::toString(static_cast<midi::RepeatRate>(rate_)));
    p.setFont(t.ui(11));
    button(p, QRectF(left, y, 86, 23), "Repeat " + rate, status_.noteRepeat, [this] { s_.node().setNoteRepeat(!status_.noteRepeat); },
           "Hold a pad to repeat it in time. Wheel or right-click changes the speed.", ButtonLook::Chip);
    auto& z = zone(QRectF(left, y, 86, 23), "Hold a pad to repeat it in time. Wheel or right-click changes the speed.");
    z.cursor = Qt::PointingHandCursor;
    z.press = [this](const QMouseEvent&) { s_.node().setNoteRepeat(!status_.noteRepeat); };
    const auto set = [this](int r) {
        rate_ = std::clamp(r, 0, midi::kRepeatRateCount - 1);
        s_.node().setRepeatRate(static_cast<midi::RepeatRate>(rate_));
        update();
    };
    z.wheel = [this, set](int n) { set(rate_ + n); };
    z.menu = [this, set](QPoint at) {
        QMenu menu(this);
        for (int i = 0; i < midi::kRepeatRateCount; ++i)
            menu.addAction(QString::fromUtf8(midi::toString(static_cast<midi::RepeatRate>(i))), this, [set, i] { set(i); });
        menu.exec(at);
    };
    button(p, QRectF(left + 92, y, 72, 23), "16 levels", status_.sixteenLevels, [this] { s_.node().setSixteenLevels(!status_.sixteenLevels); },
           "Spreads the last pad you hit over all 16 pads, from soft to hard", ButtonLook::Chip);
    button(p, QRectF(left + 170, y, 48, 23), "Rec", s_.recording(), [this] { s_.setRecording(!s_.recording()); },
           "Record what you play into the current pattern", ButtonLook::Chip, Icon::None, t.accent2);
}

// ------------------------------------------------------------------ deck

namespace {
constexpr double kSecondsPerTurn = 60.0 / (100.0 / 3.0);   // 33 1/3 rpm
}

DeckView::DeckView(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setAcceptDrops(true);
    setMinimumSize(250, 250);
    sample_ = s_.bank().get(source_);
    connect(&s_, &Studio::tick, this, [this] {
        const double at = s_.node().deck.seconds();
        const float level = s_.node().deck.inputLevel();
        if (std::abs(at - lastDrawn_) > 1e-4 || std::abs(level - lastLevel_) > 0.01f) {
            lastDrawn_ = at;
            lastLevel_ = level;
            update();
        }
    });
}

void DeckView::addChips(Panel& panel)
{
    panel_ = &panel;
    auto* loadChip = panel.addChip("Load");
    connect(loadChip, &QPushButton::clicked, this, [this, loadChip] {
        QMenu m(this);
        for (const auto& b : studio::SampleBank::builtins())
            m.addAction(QString::fromUtf8(b.name.data(), static_cast<int>(b.name.size())), this, [this, uri = std::string(b.uri)] { load(uri); });
        m.addSeparator();
        m.addAction("WAV file…", this, [this] {
            const auto f = QFileDialog::getOpenFileName(this, "Load a sound on the deck", {}, "WAV files (*.wav *.WAV)");
            if (!f.isEmpty())
                load(f.toStdString());
        });
        m.exec(loadChip->mapToGlobal(QPoint(0, loadChip->height() + 2)));
    });
    auto* source = panel.addChip("Mouse");
    source->setToolTip("What moves the record: the mouse, or a timecode vinyl on inputs 1 and 2");
    connect(source, &QPushButton::clicked, this, [this, source] {
        QMenu m(this);
        const auto use = [this, source](const QString& id) {
            timecode_ = id;
            source->setText(id.isEmpty() ? "Mouse" : "Timecode");
            if (!id.isEmpty())
                s_.needInputs();
            reload();
        };
        auto* a = m.addAction("Mouse and motor", this, [use] { use({}); });
        a->setCheckable(true);
        a->setChecked(timecode_.isEmpty());
        m.addSection("Timecode record");
        for (const auto& f : vinyl::timecodeFormats()) {
            const auto id = QString::fromUtf8(f.id.data(), static_cast<int>(f.id.size()));
            auto* b = m.addAction(QString::fromUtf8(f.description.data(), static_cast<int>(f.description.size())), this, [use, id] { use(id); });
            b->setCheckable(true);
            b->setChecked(id == timecode_);
        }
        m.addSeparator();
        auto* abs = m.addAction("Needle position sets the sample position", this, [this] { s_.node().deck.absolute = !s_.node().deck.absolute; });
        abs->setCheckable(true);
        abs->setChecked(s_.node().deck.absolute);
        m.exec(source->mapToGlobal(QPoint(0, source->height() + 2)));
    });
}

void DeckView::load(const std::string& source)
{
    std::string error;
    auto s = s_.bank().get(source, &error);
    if (!s) {
        Q_EMIT s_.message("Could not load it on the deck: " + qs(error));
        return;
    }
    source_ = source;
    sample_ = std::move(s);
    reload();
}

void DeckView::reload()
{
    std::shared_ptr<const vinyl::TimecodeLookup> lookup;
    if (!timecode_.isEmpty())
        if (const auto* f = vinyl::findTimecodeFormat(timecode_.toStdString()))
            lookup = vinyl::TimecodeLookup::build(*f);
    s_.node().deck.load(sample_, std::move(lookup));
    update();
}

void DeckView::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasFormat(kSampleMime) || e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void DeckView::dropEvent(QDropEvent* e)
{
    if (e->mimeData()->hasFormat(kSampleMime))
        load(e->mimeData()->data(kSampleMime).toStdString());
    else if (const auto urls = e->mimeData()->urls(); !urls.isEmpty())
        load(urls.first().toLocalFile().toStdString());
    e->acceptProposedAction();
}

void DeckView::paint(QPainter& p)
{
    const auto& t = theme();
    auto& deck = s_.node().deck;
    const double at = deck.seconds(), speed = deck.speed(), length = sample_ ? sample_->seconds() : 1.0;

    p.setFont(t.ui(12, QFont::DemiBold));
    p.setPen(t.text);
    p.drawText(QRectF(14, 8, width() - 110, 17), Qt::AlignVCenter,
               p.fontMetrics().elidedText(qs(studio::sampleDisplayName(source_)), Qt::ElideMiddle, width() - 112));
    p.setFont(t.ui(10.5));
    p.setPen(t.mute);
    p.drawText(QRectF(14, 25, width() - 110, 15), Qt::AlignVCenter,
               timecode_.isEmpty() ? QString("Drag the record to scratch")
               : deck.timecodeLocked() ? QString("Timecode locked")
               : deck.inputLevel() > 0.005f ? QString("Reading timecode…") : QString("No signal on inputs 1 and 2"));
    p.setFont(t.digits(15));
    p.setPen(t.accent);
    p.drawText(QRectF(width() - 104, 6, 92, 20), Qt::AlignRight | Qt::AlignVCenter,
               QString("%1%2×").arg(speed < -0.005 ? "−" : "").arg(std::abs(speed), 0, 'f', 2));
    p.setFont(t.ui(10));
    p.setPen(t.mute);
    p.drawText(QRectF(width() - 104, 26, 92, 14), Qt::AlignRight | Qt::AlignVCenter, speed < -0.02 ? "reverse" : speed > 0.02 ? "forward" : "stopped");

    // Platter
    const double size = std::clamp(std::min<double>(width() - 28, height() - 170), 60.0, 460.0), radius = size / 2;
    const double waveY = std::min(height() - 118.0, 46 + size + 14), knobsY = waveY + 56;
    const QPointF c(width() / 2.0, 46 + radius);
    p.setPen(QPen(t.line2, 1));
    p.setBrush(mix(t.bg0, t.bg2, 0.3));
    p.drawEllipse(c, radius, radius);
    const double turn = at / kSecondsPerTurn * 2 * M_PI;
    for (int i = 0; i < 60; ++i) {   // strobe dots turn with the record
        const double a = turn + i * M_PI / 30;
        const QPointF d(std::cos(a), std::sin(a));
        p.setPen(QPen(t.line2, i % 5 ? 1 : 2));
        p.drawLine(c + d * radius * 0.96, c + d * radius * (i % 5 ? 0.93 : 0.90));
    }
    const double vinyl = radius * 0.86;
    QRadialGradient vg(c, vinyl);
    vg.setColorAt(0, QColor(0x1a, 0x1d, 0x24));
    vg.setColorAt(1, QColor(0x07, 0x08, 0x0b));
    p.setPen(Qt::NoPen);
    p.setBrush(vg);
    p.drawEllipse(c, vinyl, vinyl);
    p.setBrush(Qt::NoBrush);
    for (double r = vinyl * 0.47; r < vinyl * 0.98; r += 2.6) {
        p.setPen(QPen(withAlpha(Qt::white, 0.028 + 0.02 * std::sin(r)), 1));
        p.drawEllipse(c, r, r);
    }
    QConicalGradient shine(c, 40);   // the light stays put while the record turns
    for (const double a : {0.0, 0.5}) {
        shine.setColorAt(a, withAlpha(Qt::white, 0.10));
        shine.setColorAt(a + 0.12, withAlpha(Qt::white, 0.0));
        shine.setColorAt(a + 0.38, withAlpha(Qt::white, 0.0));
    }
    shine.setColorAt(1.0, withAlpha(Qt::white, 0.10));
    p.setPen(Qt::NoPen);
    p.setBrush(shine);
    p.drawEllipse(c, vinyl, vinyl);
    // Progress ring
    const QRectF ring(c.x() - vinyl, c.y() - vinyl, vinyl * 2, vinyl * 2);
    const double progress = std::clamp(length > 0 ? (at - std::floor(at / length) * length) / length : 0.0, 0.0, 1.0);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(t.accent, 3, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(ring, 90 * 16, qRound(-360 * 16 * progress));
    // Label with a marker line, so turning is easy to see
    const double label = vinyl * 0.42;
    p.setPen(Qt::NoPen);
    p.setBrush(t.accent2);
    p.drawEllipse(c, label, label);
    p.save();
    p.translate(c);
    p.rotate(turn * 180 / M_PI);
    p.setPen(QPen(Qt::white, 3, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(0, -label * 1.08), QPointF(0, -vinyl * 0.93));
    if (label > 26) {
        p.setPen(QColor(0x2a, 0x0a, 0x18));
        p.setFont(t.ui(std::min(12.0, label * 0.27), QFont::ExtraBold));
        p.drawText(QRectF(-label, -label * 0.62, label * 2, label * 0.4), Qt::AlignCenter, "freestudio");
        p.setFont(t.digits(std::min(10.0, label * 0.22)));
        p.drawText(QRectF(-label, label * 0.22, label * 2, label * 0.35), Qt::AlignCenter, QString::number(progress * length, 'f', 2));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xd8, 0xdc, 0xe6));
    p.drawEllipse(QPointF(0, 0), 4, 4);
    p.restore();
    if (timecode_.isEmpty()) {
        auto& z = zone(QRectF(c.x() - radius, c.y() - radius, size, size), "Grab the record and drag it round");
        z.cursor = Qt::OpenHandCursor;
        const auto angle = [c](const QPointF& pos) { return std::atan2(pos.y() - c.y(), pos.x() - c.x()); };
        z.press = [this, angle](const QMouseEvent& e) {
            lastAngle_ = angle(e.position());
            grab_ = s_.node().deck.seconds();
            s_.node().deck.hold(grab_);
        };
        z.move = [this, angle](const QMouseEvent& e) {
            const double a = angle(e.position());
            grab_ += std::remainder(a - lastAngle_, 2 * M_PI) / (2 * M_PI) * kSecondsPerTurn;
            lastAngle_ = a;
            s_.node().deck.hold(grab_);
            update();
        };
        z.release = [this](const QMouseEvent&) { s_.node().deck.letGo(); };
    }

    // Waveform
    const QRectF w(14, waveY, width() - 28, 46);
    p.setPen(t.line);
    p.setBrush(t.lcd);
    p.drawRoundedRect(w, 7, 7);
    if (sample_) {
        const int bars = static_cast<int>((w.width() - 8) / 2);
        const auto n = sample_->left.size();
        p.setPen(Qt::NoPen);
        for (int i = 0; i < bars; ++i) {
            const auto a = n * static_cast<std::size_t>(i) / static_cast<std::size_t>(bars), b = n * static_cast<std::size_t>(i + 1) / static_cast<std::size_t>(bars);
            float peak = 0;
            for (std::size_t k = a; k < b; k += std::max<std::size_t>(1, (b - a) / 32))
                peak = std::max(peak, std::abs(sample_->left[k]));
            const double h = std::max(1.0, static_cast<double>(peak) * (w.height() - 8));
            p.setBrush(static_cast<double>(i) / bars < progress ? t.accent2 : mix(t.accent2, t.bg0, 0.65));
            p.drawRect(QRectF(w.left() + 4 + i * 2, w.center().y() - h / 2, 1.3, h));
        }
        p.fillRect(QRectF(w.left() + 4 + progress * (w.width() - 8), w.top() + 2, 1.5, w.height() - 4), Qt::white);
    }
    auto& wz = zone(w, "Click to move the needle");
    const auto seek = [this, w, length](const QMouseEvent& e) {
        s_.node().deck.seek(std::clamp((e.position().x() - w.left() - 4) / (w.width() - 8), 0.0, 0.999) * length);
    };
    wz.press = seek;
    wz.move = seek;

    // Motor, loop and knobs
    const double cell = 46, x0 = width() / 2.0 - (cell * 4 + 74) / 2;
    button(p, QRectF(x0, knobsY + 6, 32, 28), {}, deck.motor(), [this] { s_.node().deck.setMotor(!s_.node().deck.motor()); update(); },
           "Start or stop the motor", ButtonLook::Plain, deck.motor() ? Icon::Pause : Icon::Play);
    button(p, QRectF(x0 + 36, knobsY + 6, 32, 28), {}, deck.loop, [this] { s_.node().deck.loop = !s_.node().deck.loop; update(); },
           "Loop the sound", ButtonLook::Plain, Icon::Loop);
    struct Dial {
        const char* name;
        double value, min, max, fallback;
        std::function<void(double)> set;
        std::function<QString(double)> text;
        QColor color;
        const char* target;
    };
    const auto percent = [](double v) { return QString("%1%").arg(std::lround(v * 100)); };
    const Dial dials[] = {
        {"GAIN", static_cast<double>(deck.gain.load()), 0, 1.5, 0.8, [this](double v) { s_.node().deck.gain = static_cast<float>(v); }, percent, t.accent, "deck/gain"},
        {"FILTER", static_cast<double>(deck.filter.load()), -1, 1, 0, [this](double v) { s_.node().deck.filter = static_cast<float>(std::abs(v) < 0.04 ? 0 : v); },
         [](double v) { return std::abs(v) < 0.04 ? QString("off") : v < 0 ? QString("low-pass") : QString("high-pass"); }, t.gold, "deck/filter"},
        {"PITCH", static_cast<double>(deck.pitch.load()), -0.5, 0.5, 0, [this](double v) { s_.node().deck.pitch = static_cast<float>(v); },
         [](double v) { return QString("%1%2%").arg(v > 0 ? "+" : "").arg(v * 100, 0, 'f', 1); }, t.accent2, ""},
        {"INSERT", static_cast<double>(s_.node().deckInsert.load()), 0, static_cast<double>(s_.project().mixer.size()) - 1, 8, [this](double v) { s_.node().deckInsert = static_cast<int>(std::lround(v)); },
         [this](double v) { return qs(s_.project().mixer[static_cast<std::size_t>(std::lround(v))].name); }, rgb(0x5ec8ff), ""},
    };
    for (int i = 0; i < 4; ++i) {
        const auto& d = dials[i];
        const QRectF r(x0 + 80 + i * cell, knobsY + 4, 32, 32);
        Param v{d.name, d.value, d.min, d.max, d.fallback, [this, set = d.set](double x) { set(x); update(); }, d.text, d.target};
        if (i == 3)
            v.step = 1;
        knob(p, r, v, d.color, d.min < 0);
        p.setPen(t.mute);
        p.setFont(t.ui(8.5));
        p.drawText(QRectF(r.left() - 8, r.bottom() + 3, 48, 12), Qt::AlignCenter, d.name);
    }
}

} // namespace freestudio::app
