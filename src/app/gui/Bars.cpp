#include "Bars.hpp"

#include <QInputDialog>
#include <QMenu>
#include <QMouseEvent>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace freestudio::app {

TransportBar::TransportBar(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setFixedHeight(52);
    setMinimumWidth(640);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(&s_, &Studio::tick, this, &TransportBar::refresh);
    connect(&s_, &Studio::projectChanged, this, &Surface::update);
    connect(&s_, &Studio::selectionChanged, this, &Surface::update);
    connect(&s_, &Studio::transportChanged, this, &Surface::update);
}

void TransportBar::refresh()
{
    bool dirty = false, sound = false;
    while (const auto v = s_.node().popScope()) {
        scope_[scopeAt_] = *v;
        scopeAt_ = (scopeAt_ + 1) % scope_.size();
        sound = sound || std::abs(*v) > 1e-4f;
        dirty = true;
    }
    if (!sound && scopeQuiet_)
        dirty = false;   // nothing moves on a silent scope
    if (dirty)
        scopeQuiet_ = !sound;
    if (const auto tick = static_cast<qint64>(s_.position()); tick != shownTick_) {
        shownTick_ = tick;
        dirty = true;
    }
    if (dirty)
        update();
}

void TransportBar::fillPatternMenu(QMenu& m, Studio& s, QWidget* parent)
{
    const auto& patterns = s.project().patterns;
    for (std::size_t i = 0; i < patterns.size(); ++i) {
        auto* a = m.addAction(QString("%1 · %2").arg(i + 1, 2, 10, QChar('0')).arg(qs(patterns[i].name)), &s, [&s, i] { s.selectPattern(static_cast<int>(i)); });
        a->setCheckable(true);
        a->setChecked(static_cast<int>(i) == s.patternIndex());
    }
    m.addSeparator();
    m.addAction("New pattern", &s, [&s] { s.addPattern(); });
    m.addAction("Duplicate pattern", &s, [&s] { s.addPattern(true); });
    m.addAction("Rename pattern…", parent, [&s, parent] {
        bool ok = false;
        const auto name = QInputDialog::getText(parent, "Rename pattern", "Name", QLineEdit::Normal, qs(s.pattern().name), &ok);
        if (ok && !name.trimmed().isEmpty())
            s.editPattern("Rename pattern", [&](core::Pattern& p) { p.name = name.trimmed().toStdString(); });
    });
    m.addAction("Delete pattern", &s, [&s] { s.removePattern(s.patternIndex()); })->setEnabled(patterns.size() > 1);
}

void TransportBar::paint(QPainter& p)
{
    const auto& t = theme();
    double x = 4;
    const double y = 9, h = 34;
    const auto look = ButtonLook::Plain;
    button(p, {x, y, 34, h}, {}, false, [this] { s_.seek(0); }, "Back to the start", look, Icon::Rewind);
    button(p, {x + 38, y, 40, h}, {}, s_.playing(), [this] { s_.togglePlay(); }, "Play or stop (Space)", look, s_.playing() ? Icon::Pause : Icon::Play);
    button(p, {x + 82, y, 34, h}, {}, false, [this] { s_.stop(); }, "Stop", look, Icon::Stop);
    button(p, {x + 120, y, 34, h}, {}, s_.recording(), [this] { s_.setRecording(!s_.recording()); },
           "Record pads and keys into the pattern", look, Icon::Record, t.accent2);
    button(p, {x + 158, y, 34, h}, {}, s_.loop(), [this] { s_.setLoop(!s_.loop()); }, "Loop the song", look, Icon::Loop);
    button(p, {x + 196, y, 34, h}, {}, s_.metronome(), [this] { s_.setMetronome(!s_.metronome()); }, "Metronome", look, Icon::Metronome);
    x += 240;
    p.setFont(t.ui(10.5, QFont::Bold));
    button(p, {x, y, 66, h}, "PATTERN", !s_.songMode(), [this] { s_.setSongMode(false); }, "Loop the current pattern (L switches)", look, Icon::None, t.accent);
    button(p, {x + 69, y, 50, h}, "SONG", s_.songMode(), [this] { s_.setSongMode(true); }, "Play the playlist (L switches)", look, Icon::None, t.accent);
    x += 129;

    // LCD
    const double scopeW = width() - x > 500 ? 110 : 0;
    const QRectF lcd(x, 3, std::min(width() - x - scopeW - 6, 470.0), 46);
    p.setPen(t.line2);
    p.setBrush(t.lcd);
    p.drawRoundedRect(lcd, 8, 8);
    const auto cell = [&](double cx, double w, const QString& name, const QString& value, const QColor& color, double size) {
        p.setFont(t.digits(8));
        p.setPen(t.dim);
        p.drawText(QRectF(cx, lcd.top() + 5, w, 11), Qt::AlignVCenter, name);
        p.setFont(t.digits(size));
        p.setPen(color);
        p.drawText(QRectF(cx, lcd.top() + 17, w, 24), Qt::AlignVCenter, p.fontMetrics().elidedText(value, Qt::ElideRight, static_cast<int>(w)));
    };
    const auto pos = static_cast<core::Ticks>(std::max(0.0, s_.position()));
    const auto two = [](qint64 v) { return QString("%1").arg(v, 2, 10, QChar('0')); };
    cell(lcd.left() + 12, 104, "POSITION",
         QString("%1:%2:%3").arg(pos / core::kBarTicks + 1, 3, 10, QChar('0')).arg(two(pos % core::kBarTicks / core::kPpq + 1)).arg(two(pos % core::kPpq / core::kStepTicks + 1)),
         t.accent, 16);
    const auto& project = s_.project();
    cell(lcd.left() + 124, 60, "TEMPO", QString::number(project.tempoBpm, 'f', 1), t.text, 13);
    Param tempo{"Tempo", project.tempoBpm, 40, 240, 140,
                [this](double v) { s_.edit("Change tempo", [v](core::Project& q) { q.tempoBpm = std::round(v * 10) / 10; }, "tempo"); },
                [](double v) { return QString("%1 BPM").arg(v, 0, 'f', 1); }, "transport/tempo", 1.0, 400, true};
    param({lcd.left() + 120, lcd.top(), 62, 46}, tempo);
    cell(lcd.left() + 188, 34, "SIG", "4/4", t.mute, 13);
    cell(lcd.left() + 226, 44, "SWING", QString("%1%").arg(std::lround(project.swing)), t.text, 13);
    Param swing{"Swing", project.swing, 50, 75, 50, [this](double v) { s_.edit("Change swing", [v](core::Project& q) { q.swing = std::round(v); }, "swing"); },
                [](double v) { return QString("%1%").arg(std::lround(v)); }, {}, 1.0, 160, true};
    param({lcd.left() + 222, lcd.top(), 46, 46}, swing);
    const QRectF pat(lcd.left() + 274, lcd.top(), lcd.width() - 280, 46);
    cell(pat.left(), pat.width(), "PATTERN", QString("%1 · %2 ▾").arg(two(s_.patternIndex() + 1), qs(s_.pattern().name)), t.gold, 12);
    auto& z = zone(pat, "Pick, add or rename patterns");
    z.cursor = Qt::PointingHandCursor;
    z.press = [this, pat](const QMouseEvent&) {
        // Queued, so the press finishes before the menu's own event loop starts.
        QMetaObject::invokeMethod(this, [this, pat] {
            QMenu m(this);
            fillPatternMenu(m, s_, this);
            m.exec(mapToGlobal(QPointF(pat.left(), pat.bottom() + 3).toPoint()));
        }, Qt::QueuedConnection);
    };
    z.wheel = [this](int n) {
        s_.selectPattern(std::clamp(s_.patternIndex() - n, 0, static_cast<int>(s_.project().patterns.size()) - 1));
    };

    if (scopeW > 0) {
        const QRectF r(lcd.right() + 8, 9, scopeW - 4, 34);
        p.setPen(t.line);
        p.setBrush(t.lcd);
        p.drawRoundedRect(r, 7, 7);
        QPolygonF line;
        for (std::size_t i = 0; i < scope_.size(); ++i)
            line << QPointF(r.left() + 5 + (r.width() - 10) * static_cast<double>(i) / static_cast<double>(scope_.size() - 1),
                            r.center().y() - std::clamp(static_cast<double>(scope_[(scopeAt_ + i) % scope_.size()]), -1.0, 1.0) * 14);
        p.setPen(QPen(t.accent, 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(line);
    }
}

StatusBar::StatusBar(Studio& studio, QWidget* parent) : Surface(parent), s_(studio)
{
    setFixedHeight(26);
    messageAge_.start();
    connect(&s_, &Studio::message, this, [this](const QString& m) {
        message_ = m;
        messageAge_.restart();
        update();
    });
    connect(&s_, &Studio::projectChanged, this, &Surface::update);
    connect(&s_, &Studio::devicesChanged, this, &Surface::update);
    connect(&s_, &Studio::tick, this, [this] {
        if (++ticks_ % 15 == 0)
            update();
    });
}

void StatusBar::paint(QPainter& p)
{
    const auto& t = theme();
    p.fillRect(rect(), t.bg1);
    p.fillRect(QRectF(0, 0, width(), 1), t.line);
    p.setFont(t.ui(10.5));
    double x = 14;
    const auto text = [&](const QString& s, const QColor& c) {
        const double w = p.fontMetrics().horizontalAdvance(s);
        p.setPen(c);
        p.drawText(QRectF(x, 1, w + 2, height() - 1), Qt::AlignVCenter, s);
        x += w + 18;
    };
    p.setPen(Qt::NoPen);
    p.setBrush(s_.modified() ? t.gold : t.accent);
    p.drawEllipse(QPointF(x + 3, height() / 2.0), 3, 3);
    x += 13;
    text(s_.title() + (s_.modified() ? " · not saved" : ""), t.text);

    auto& audio = s_.audio();
    const double audioX = x;
    const bool silent = !audio.running() || audio.activeBackend() == io::BackendKind::Dummy;
    if (silent) {
        text("No sound card: click to set up audio", rgb(0xff8b95));
    } else {
        const auto c = audio.actualConfig();
        const auto kind = io::toString(audio.activeBackend());
        text(QString("%1 · %2 kHz · %3 samples · %4 ms").arg(QString::fromUtf8(kind.data(), static_cast<int>(kind.size())))
                 .arg(c.sampleRate / 1000).arg(c.bufferSize).arg(audio.latency().outputMs(), 0, 'f', 1), t.mute);
    }
    auto& z = zone({audioX - 6, 0, x - audioX, static_cast<double>(height())}, "Audio settings");
    z.cursor = Qt::PointingHandCursor;
    z.press = [this](const QMouseEvent&) {
        if (openAudioSettings)
            QMetaObject::invokeMethod(this, [this] { openAudioSettings(); }, Qt::QueuedConnection);
    };
    text(QString("CPU %1%").arg(std::lround(s_.node().cpuLoad() * 100)), t.mute);
    if (const auto n = audio.xruns(); n > 0)
        text(QString("%1 dropouts").arg(n), t.gold);
    text("MIDI " + (s_.midiName().isEmpty() ? QString("none") : s_.midiName()), t.mute);

    const bool recent = !message_.isEmpty() && messageAge_.elapsed() < 8000;
    const auto right = !s_.learning().isEmpty() ? QString("Move a knob or press a pad on your controller… (Esc cancels)")
                       : recent                 ? message_
                       : s_.undoLabel().isEmpty() ? QString() : "Undo: " + s_.undoLabel();
    p.setPen(recent || !s_.learning().isEmpty() ? t.accent : t.mute);
    const double w = width() - x - 14;
    if (w > 60)
        p.drawText(QRectF(x, 1, w, height() - 1), Qt::AlignRight | Qt::AlignVCenter, p.fontMetrics().elidedText(right, Qt::ElideRight, static_cast<int>(w)));
}

} // namespace freestudio::app
