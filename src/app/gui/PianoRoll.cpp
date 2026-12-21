#include "PianoRoll.hpp"

#include "Panel.hpp"

#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>

namespace freestudio::app {

namespace {
constexpr double kKeys = 54, kRuler = 16, kVelocity = 58;
constexpr std::array kNoteNames{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
struct Scale {
    const char* name;
    unsigned mask;   // bit n = n semitones above the root
};
constexpr std::array kScales{
    Scale{"Off", 0xFFF},          Scale{"major", 0b101010110101},          Scale{"minor", 0b010110101101},
    Scale{"harmonic minor", 0b100110101101}, Scale{"phrygian", 0b010110101011}, Scale{"dorian", 0b011010101101},
    Scale{"minor pentatonic", 0b010010101001}, Scale{"blues", 0b010011101001},
};
struct Snap {
    const char* name;
    core::Ticks ticks;
};
constexpr std::array kSnaps{Snap{"1/4", 960}, Snap{"1/8", 480}, Snap{"1/8T", 320}, Snap{"1/16", 240},
                            Snap{"1/16T", 160}, Snap{"1/32", 120}, Snap{"Off", 1}};
bool black(int key) { return (1 << (key % 12)) & 0b010101001010; }
QString keyName(int key) { return QString("%1%2").arg(kNoteNames[static_cast<std::size_t>(key % 12)]).arg(key / 12 - 1); }
} // namespace

PianoRoll::PianoRoll(Studio& studio, QWidget* parent) : TimeCanvas(parent), s_(studio)
{
    setMinimumSize(240, 160);
    connect(&s_, &Studio::projectChanged, this, [this] {
        std::erase_if(selected_, [n = static_cast<int>(notes().size())](int i) { return i >= n; });
        update();
    });
    connect(&s_, &Studio::selectionChanged, this, [this] {
        const auto* c = s_.channel();
        const auto now = (c ? c->id : std::string()) + s_.pattern().id;
        if (now != shown_) {   // another channel or pattern: show where its notes are
            shown_ = now;
            selected_.clear();
            focusNotes();
        }
        update();
    });
    connect(&s_, &Studio::tick, this, &PianoRoll::refresh);
    v_->setRange(0, static_cast<int>(128 * rowHeight()));
    focusNotes();
}

void PianoRoll::addChips(Panel& panel)
{
    auto* scale = panel.addChip({});
    const auto name = [this, scale] {
        scale->setText(scale_ == 0 ? QString("Scale: off")
                                   : QString("%1 %2").arg(kNoteNames[static_cast<std::size_t>(root_)]).arg(kScales[static_cast<std::size_t>(scale_)].name));
    };
    name();
    scale->setToolTip("Highlights the notes of a scale");
    connect(scale, &QPushButton::clicked, this, [this, scale, name] {
        QMenu m(this);
        for (std::size_t i = 0; i < kScales.size(); ++i) {
            auto* a = m.addAction(kScales[i].name, this, [this, i, name] { scale_ = static_cast<int>(i); name(); update(); });
            a->setCheckable(true);
            a->setChecked(static_cast<int>(i) == scale_);
        }
        m.addSeparator();
        auto* roots = m.addMenu("Root note");
        for (int i = 0; i < 12; ++i) {
            auto* a = roots->addAction(kNoteNames[static_cast<std::size_t>(i)], this, [this, i, name] { root_ = i; name(); update(); });
            a->setCheckable(true);
            a->setChecked(i == root_);
        }
        m.exec(scale->mapToGlobal(QPoint(0, scale->height() + 2)));
    });
    auto* snap = panel.addChip("Snap 1/16");
    connect(snap, &QPushButton::clicked, this, [this, snap] {
        QMenu m(this);
        for (const auto& s : kSnaps) {
            auto* a = m.addAction(s.name, this, [this, s, snap] {
                snap_ = s.ticks;
                snap->setText(QString("Snap ") + QString(s.name).toLower());
                update();
            });
            a->setCheckable(true);
            a->setChecked(s.ticks == snap_);
        }
        m.exec(snap->mapToGlobal(QPoint(0, snap->height() + 2)));
    });
    auto* slide = panel.addChip("Slide", true);
    slide->setToolTip("New notes glide from the note before them (808 and Pluck). With notes selected: turns slide on or off for those.");
    connect(slide, &QPushButton::toggled, this, [this](bool on) {
        slide_ = on;
        if (!selected_.empty())
            editNotes("Slide notes", [&](auto& n) {
                for (const int i : selected_)
                    n[static_cast<std::size_t>(i)].slide = on;
            });
    });
    auto* ghost = panel.addChip("Ghosts", true);
    ghost->setChecked(true);
    ghost->setToolTip("Shows the notes of the other melodic channels");
    connect(ghost, &QPushButton::toggled, this, [this](bool on) { ghosts_ = on; update(); });
    const auto title = [this, &panel] { panel.setSubtitle(s_.channel() ? qs(s_.channel()->name) : QString()); };
    connect(&s_, &Studio::selectionChanged, &panel, title);
    connect(&s_, &Studio::projectChanged, &panel, title);
    title();
}

const std::vector<core::Note>& PianoRoll::notes() const
{
    static const std::vector<core::Note> kNone;
    const auto* c = s_.channel();
    const auto* lane = c ? s_.pattern().lane(c->id) : nullptr;
    return lane ? lane->notes : kNone;
}

void PianoRoll::editNotes(const QString& label, const std::function<void(std::vector<core::Note>&)>& change, const QString& merge)
{
    const auto* c = s_.channel();
    if (!c)
        return;
    s_.editPattern(label, [&, id = c->id](core::Pattern& p) { change(p.laneFor(id).notes); }, merge);
}

QRectF PianoRoll::gridRect() const { return {kKeys, kRuler, width() - kKeys, height() - kVelocity - kRuler}; }
QRectF PianoRoll::velocityRect() const { return {kKeys, height() - kVelocity, width() - kKeys, kVelocity}; }
double PianoRoll::xOf(double tick) const { return kKeys + tick * tickWidth() - scrollX(); }
double PianoRoll::yOf(int key) const { return kRuler + (127 - key) * rowHeight() - scrollY(); }
double PianoRoll::tickAt(double x) const { return (x - kKeys + scrollX()) / tickWidth(); }
int PianoRoll::keyAt(double y) const { return std::clamp(127 - static_cast<int>(std::floor((y - kRuler + scrollY()) / rowHeight())), 0, 127); }

core::Ticks PianoRoll::snapped(double tick, bool floor) const
{
    const double g = static_cast<double>(snap_);
    return static_cast<core::Ticks>((floor ? std::floor(tick / g) : std::round(tick / g)) * g);
}

bool PianoRoll::inScale(int key) const { return kScales[static_cast<std::size_t>(scale_)].mask >> ((key - root_ + 12) % 12) & 1u; }

void PianoRoll::focusNotes()
{
    int key = 60;
    if (const auto& n = notes(); !n.empty()) {
        const auto [lo, hi] = std::minmax_element(n.begin(), n.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
        key = (lo->key + hi->key) / 2;
    } else if (const auto* c = s_.channel()) {
        key = studio::defaultKey(*c);
    }
    scrollTo(0, (127 - key) * rowHeight() - gridRect().height() / 2);
}

void PianoRoll::resizeEvent(QResizeEvent* e)
{
    TimeCanvas::resizeEvent(e);
    if (e->oldSize().height() < 50)
        focusNotes();
}

void PianoRoll::refresh()
{
    const double pos = s_.patternPosition();
    const double x = pos < 0 ? -1 : std::round(xOf(pos));
    if (x != lastX_) {
        lastX_ = x;
        update();
    }
}

int PianoRoll::noteAt(const QPointF& pos, bool* edge) const
{
    const auto& all = notes();
    for (int i = static_cast<int>(all.size()) - 1; i >= 0; --i) {
        const auto& n = all[static_cast<std::size_t>(i)];
        const QRectF r(xOf(static_cast<double>(n.start)), yOf(n.key), std::max(5.0, static_cast<double>(n.length) * tickWidth()), rowHeight());
        if (r.contains(pos)) {
            if (edge)
                *edge = pos.x() > r.right() - std::min(8.0, r.width() / 3);
            return i;
        }
    }
    return -1;
}

void PianoRoll::audition(int key)
{
    if (key == sounding_)
        return;
    if (sounding_ >= 0)
        s_.node().noteOff(soundingChannel_, sounding_);
    sounding_ = key;
    if (key >= 0) {
        soundingChannel_ = s_.channelIndex();
        s_.node().noteOn(soundingChannel_, key, 0.75f);
    }
}

void PianoRoll::leaveEvent(QEvent* e)
{
    if (drag_ == Drag::None)
        audition(-1);
    TimeCanvas::leaveEvent(e);
}

void PianoRoll::gridPress(const QMouseEvent& e)
{
    const QPointF pos = e.position();
    from_ = pos;
    merge_ = QString("roll%1").arg(++gesture_);
    bool edge = false;
    const int hit = noteAt(pos, &edge);
    if (e.button() == Qt::RightButton) {
        drag_ = Drag::Erase;
        gridMove(e);
        return;
    }
    if (e.modifiers() & Qt::ControlModifier) {
        drag_ = Drag::Select;
        band_ = QRectF(pos, QSizeF());
        return;
    }
    if (hit < 0) {
        const auto tick = snapped(tickAt(pos.x()), true);
        if (tick < 0 || tick >= s_.pattern().length)
            return;
        const int key = keyAt(pos.y());
        editNotes("Draw note", [&](auto& n) {
            n.push_back({tick, lastLength_, static_cast<std::uint8_t>(key), 0.8f, slide_});
        }, merge_);
        selected_ = {static_cast<int>(notes().size()) - 1};
        grabbed_ = *selected_.begin();
        drag_ = Drag::Move;
    } else {
        if (!selected_.contains(hit)) {
            if (!(e.modifiers() & Qt::ShiftModifier))
                selected_.clear();
            selected_.insert(hit);
        }
        grabbed_ = hit;
        drag_ = edge ? Drag::Resize : Drag::Move;
    }
    before_ = notes();
    audition(before_[static_cast<std::size_t>(grabbed_)].key);
    update();
}

void PianoRoll::gridMove(const QMouseEvent& e)
{
    const QPointF pos = e.position();
    switch (drag_) {
    case Drag::Erase:
        if (const int i = noteAt(pos, nullptr); i >= 0) {
            selected_.clear();
            editNotes("Erase notes", [&](auto& n) { n.erase(n.begin() + i); }, merge_);
        }
        break;
    case Drag::Select: {
        band_ = QRectF(from_, pos).normalized();
        selected_.clear();
        const auto& all = notes();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (band_.intersects(QRectF(xOf(static_cast<double>(all[i].start)), yOf(all[i].key),
                                        static_cast<double>(all[i].length) * tickWidth(), rowHeight())))
                selected_.insert(static_cast<int>(i));
        update();
        break;
    }
    case Drag::Move:
    case Drag::Resize: {
        const auto& g = before_[static_cast<std::size_t>(grabbed_)];
        const double dt = (pos.x() - from_.x()) / tickWidth();
        if (drag_ == Drag::Resize) {
            const auto end = snapped(static_cast<double>(g.start + g.length) + dt, false);
            const auto delta = std::max<core::Ticks>(end - g.start, std::max<core::Ticks>(snap_ > 1 ? snap_ / 2 : 30, 30)) - g.length;
            editNotes("Resize notes", [&](auto& n) {
                for (const int i : selected_) {
                    const auto k = static_cast<std::size_t>(i);
                    n[k].length = std::max<core::Ticks>(30, before_[k].length + delta);
                }
            }, merge_);
            lastLength_ = std::max<core::Ticks>(30, g.length + delta);
            break;
        }
        // Keep the whole selection inside the pattern and the keyboard.
        core::Ticks shift = std::abs(pos.x() - from_.x()) < 3 ? 0 : snapped(static_cast<double>(g.start) + dt, false) - g.start;
        int keys = keyAt(pos.y()) - keyAt(from_.y());
        for (const int i : selected_) {
            const auto& n = before_[static_cast<std::size_t>(i)];
            shift = std::clamp(shift, -n.start, s_.pattern().length - 1 - n.start);
            keys = std::clamp(keys, -static_cast<int>(n.key), 127 - static_cast<int>(n.key));
        }
        editNotes("Move notes", [&](auto& n) {
            for (const int i : selected_) {
                const auto k = static_cast<std::size_t>(i);
                n[k].start = before_[k].start + shift;
                n[k].key = static_cast<std::uint8_t>(before_[k].key + keys);
            }
        }, merge_);
        audition(g.key + keys);
        lastLength_ = g.length;
        break;
    }
    default: break;
    }
}

void PianoRoll::gridRelease(const QMouseEvent&)
{
    drag_ = Drag::None;
    band_ = {};
    audition(-1);
    update();
}

void PianoRoll::setVelocity(const QPointF& pos)
{
    const auto lane = velocityRect();
    const auto v = static_cast<float>(std::clamp((lane.bottom() - 5 - pos.y()) / (lane.height() - 14), 0.05, 1.0));
    const double tick = tickAt(pos.x());
    const auto& all = notes();
    double best = 9.0 / tickWidth();
    for (const auto& n : all)
        best = std::min(best, std::abs(static_cast<double>(n.start) - tick + 0.0));
    if (best >= 9.0 / tickWidth())
        return;
    editNotes("Velocity", [&](auto& n) {
        for (std::size_t i = 0; i < n.size(); ++i)
            if (std::abs(std::abs(static_cast<double>(n[i].start) - tick) - best) < 0.5 && (selected_.size() < 2 || selected_.contains(static_cast<int>(i))))
                n[i].velocity = v;
    }, merge_);
}

void PianoRoll::zoom(double factor, double x)
{
    const double tick = tickAt(x);
    const double fit = (gridRect().width() - 4) / (static_cast<double>(s_.pattern().length) / core::kStepTicks);
    stepWidth_ = std::clamp(stepWidth_ * factor, std::min(fit, 8.0), 120.0);
    setExtent(static_cast<double>(s_.pattern().length) * tickWidth(), 128 * rowHeight(), gridRect().width(), gridRect().height());
    scrollTo(tick * tickWidth() - (x - kKeys), scrollY());
    update();
}

void PianoRoll::keyPressEvent(QKeyEvent* e)
{
    const auto selectNew = [&](std::size_t count) {
        selected_.clear();
        for (std::size_t i = notes().size() - count; i < notes().size(); ++i)
            selected_.insert(static_cast<int>(i));
    };
    if (e->matches(QKeySequence::SelectAll)) {
        for (std::size_t i = 0; i < notes().size(); ++i)
            selected_.insert(static_cast<int>(i));
    } else if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
        const auto gone = selected_;
        selected_.clear();
        editNotes("Delete notes", [&](auto& n) {
            for (auto it = gone.rbegin(); it != gone.rend(); ++it)
                n.erase(n.begin() + *it);
        });
    } else if (e->key() == Qt::Key_D && e->modifiers() & Qt::ControlModifier && !selected_.empty()) {
        std::vector<core::Note> copy;
        core::Ticks lo = s_.pattern().length, hi = 0;
        for (const int i : selected_) {
            copy.push_back(notes()[static_cast<std::size_t>(i)]);
            lo = std::min(lo, copy.back().start);
            hi = std::max(hi, copy.back().start + copy.back().length);
        }
        const auto shift = std::max<core::Ticks>((hi - lo + core::kPpq - 1) / core::kPpq * core::kPpq, core::kPpq);
        for (auto& n : copy)
            n.start += shift;
        std::erase_if(copy, [&](const auto& n) { return n.start >= s_.pattern().length; });
        editNotes("Duplicate notes", [&](auto& n) { n.insert(n.end(), copy.begin(), copy.end()); });
        selectNew(copy.size());
    } else if ((e->key() == Qt::Key_Up || e->key() == Qt::Key_Down) && !selected_.empty()) {
        const int d = (e->key() == Qt::Key_Up ? 1 : -1) * (e->modifiers() & Qt::ShiftModifier ? 12 : 1);
        editNotes("Transpose notes", [&](auto& n) {
            for (const int i : selected_) {
                auto& key = n[static_cast<std::size_t>(i)].key;
                key = static_cast<std::uint8_t>(std::clamp(key + d, 0, 127));
            }
        });
    } else {
        e->ignore();
        return;
    }
    update();
}

void PianoRoll::paint(QPainter& p)
{
    const auto& t = theme();
    const auto* c = s_.channel();
    const auto& pat = s_.pattern();
    const QRectF grid = gridRect(), lane = velocityRect();
    setExtent(static_cast<double>(pat.length) * tickWidth(), 128 * rowHeight(), grid.width(), grid.height());
    const double end = xOf(static_cast<double>(pat.length));
    const QColor color = c ? rgb(c->color) : t.accent;

    // Rows
    p.save();
    p.setClipRect(grid);
    p.setRenderHint(QPainter::Antialiasing, false);
    const int top = keyAt(grid.top()), bottom = keyAt(grid.bottom() - 1);
    for (int k = bottom; k <= top; ++k) {
        const QRectF r(grid.left(), yOf(k), grid.width(), rowHeight());
        QColor bg = black(k) ? mix(t.bg0, t.bg2, 0.35) : mix(t.bg0, t.bg2, 0.85);
        if (scale_ != 0 && !inScale(k))
            bg = mix(bg, t.bg0, 0.65);
        p.fillRect(r, bg);
        p.setPen(k % 12 == 0 ? t.line2 : mix(t.bg2, t.line, 0.5));
        p.drawLine(QPointF(r.left(), r.bottom()), QPointF(r.right(), r.bottom()));
    }
    // Columns
    const auto lines = [&](double y0, double y1) {
        const core::Ticks grain = snap_ > 1 && static_cast<double>(snap_) * tickWidth() >= 7 ? snap_ : core::kPpq;
        for (core::Ticks x = std::max<core::Ticks>(0, static_cast<core::Ticks>(tickAt(kKeys)) / grain * grain); x <= pat.length; x += grain) {
            const double px = xOf(static_cast<double>(x));
            if (px > width())
                break;
            p.setPen(x % core::kBarTicks == 0 ? mix(t.line2, t.text, 0.12) : x % core::kPpq == 0 ? t.line2 : mix(t.bg1, t.line, 0.8));
            p.drawLine(QPointF(px, y0), QPointF(px, y1));
        }
    };
    lines(grid.top(), grid.bottom());
    if (end < width())
        p.fillRect(QRectF(end, grid.top(), width() - end, grid.height()), withAlpha(t.bg0, 0.65));
    p.setRenderHint(QPainter::Antialiasing);

    // Ghosts
    if (ghosts_)
        for (const auto& l : pat.lanes) {
            const auto* other = s_.project().channel(l.channelId);
            if (!other || (c && other->id == c->id) || !other->pianoRoll)
                continue;
            p.setPen(QPen(withAlpha(rgb(other->color), 0.45), 1, Qt::DashLine));
            p.setBrush(withAlpha(rgb(other->color), 0.07));
            for (const auto& n : l.notes)
                p.drawRoundedRect(QRectF(xOf(static_cast<double>(n.start)) + 1, yOf(n.key) + 1.5,
                                         std::max(3.0, static_cast<double>(n.length) * tickWidth() - 2), rowHeight() - 3), 3, 3);
        }

    // Notes
    const auto& all = notes();
    p.setFont(t.ui(9, QFont::Bold));
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& n = all[i];
        const QRectF r(xOf(static_cast<double>(n.start)) + 1, yOf(n.key) + 1, std::max(4.0, static_cast<double>(n.length) * tickWidth() - 2), rowHeight() - 2);
        if (r.right() < grid.left() || r.left() > grid.right())
            continue;
        const bool sel = selected_.contains(static_cast<int>(i));
        drawShadowedNote(p, r, mix(t.bg2, color, 0.45 + 0.55 * static_cast<double>(n.velocity)), sel);
        if (r.width() > 24) {
            p.setPen(withAlpha(Qt::black, 0.75));
            p.drawText(r.adjusted(4, 0, 0, 0), Qt::AlignVCenter, keyName(n.key));
        }
        if (n.slide) {   // a curve from the note it glides from
            const core::Note* from = nullptr;
            for (const auto& o : all)
                if (o.start < n.start && (!from || o.start > from->start))
                    from = &o;
            const QPointF b(r.left() + 4, r.center().y());
            p.setPen(QPen(t.gold, 1.8, Qt::DashLine, Qt::RoundCap));
            p.setBrush(Qt::NoBrush);
            if (from) {
                const QPointF a(std::min(xOf(static_cast<double>(from->start + from->length)), r.left()) - 5, yOf(from->key) + rowHeight() / 2);
                QPainterPath path(a);
                path.cubicTo(a + QPointF(9, 0), b - QPointF(9, 0), b);
                p.drawPath(path);
            }
            p.setPen(Qt::NoPen);
            p.setBrush(t.gold);
            p.drawEllipse(b, 2.6, 2.6);
        }
    }
    if (drag_ == Drag::Select) {
        p.setPen(QPen(t.accent, 1, Qt::DashLine));
        p.setBrush(withAlpha(t.accent, 0.1));
        p.drawRect(band_);
    }
    if (c && all.empty()) {
        p.setPen(t.mute);
        p.setFont(t.ui(11.5));
        p.drawText(grid, Qt::AlignCenter, "Click to draw a note, right-click to erase");
    }
    const double pos = s_.patternPosition();
    if (pos >= 0) {
        p.fillRect(QRectF(xOf(pos) - 3, grid.top(), 7, grid.height()), withAlpha(t.accent, 0.12));
        p.fillRect(QRectF(xOf(pos), grid.top(), 1.6, grid.height()), t.accent);
    }
    p.restore();

    // Ruler
    p.fillRect(QRectF(0, 0, width(), kRuler), t.bg1);
    p.save();
    p.setClipRect(QRectF(kKeys, 0, grid.width(), kRuler));
    p.setFont(t.digits(9.5));
    for (core::Ticks x = 0; x < pat.length; x += core::kPpq) {
        const double px = xOf(static_cast<double>(x));
        p.setPen(x % core::kBarTicks == 0 ? t.text : t.dim);
        if (x % core::kBarTicks == 0 || stepWidth_ > 12)
            p.drawText(QRectF(px + 4, 0, 60, kRuler), Qt::AlignVCenter,
                       x % core::kBarTicks == 0 ? QString::number(x / core::kBarTicks + 1)
                                                : QString("%1.%2").arg(x / core::kBarTicks + 1).arg(x / core::kPpq % 4 + 1));
    }
    p.restore();

    // Velocity lane
    p.fillRect(QRectF(0, lane.top(), width(), lane.height()), mix(t.bg0, t.bg1, 0.4));
    p.setPen(t.line);
    p.drawLine(QPointF(0, lane.top()), QPointF(width(), lane.top()));
    p.save();
    p.setClipRect(lane);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const double x = xOf(static_cast<double>(all[i].start)) + 4;
        const double h = (lane.height() - 14) * static_cast<double>(all[i].velocity);
        const QColor cc = selected_.contains(static_cast<int>(i)) ? mix(color, Qt::white, 0.65) : color;
        p.setPen(QPen(cc, 2.4, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(QPointF(x, lane.bottom() - 4), QPointF(x, lane.bottom() - 5 - h));
        p.setPen(Qt::NoPen);
        p.setBrush(cc);
        p.drawEllipse(QPointF(x, lane.bottom() - 5 - h), 3.5, 3.5);
    }
    p.restore();
    p.setPen(t.dim);
    p.setFont(t.ui(8.5));
    p.drawText(QRectF(0, lane.top(), kKeys - 4, lane.height()), Qt::AlignCenter, "VELOCITY");

    // Keyboard
    p.save();
    p.setClipRect(QRectF(0, kRuler, kKeys, grid.height()));
    p.fillRect(QRectF(0, kRuler, kKeys, grid.height()), t.keyWhite);
    for (int k = bottom; k <= top; ++k) {
        const double y = yOf(k);
        const bool on = k == sounding_;
        if (black(k)) {
            p.setPen(Qt::NoPen);
            p.setBrush(on ? color : t.keyBlack);
            p.drawRoundedRect(QRectF(-4, y, 38, rowHeight()), 2.5, 2.5);
            p.setPen(withAlpha(t.keyBlack, 0.35));
            p.drawLine(QPointF(34, y + rowHeight() / 2), QPointF(kKeys, y + rowHeight() / 2));
        } else {
            if (on)
                p.fillRect(QRectF(0, y, kKeys, rowHeight()), color);
            if (k % 12 == 0 || k % 12 == 5) {
                p.setPen(withAlpha(t.keyBlack, 0.5));
                p.drawLine(QPointF(0, y + rowHeight()), QPointF(kKeys, y + rowHeight()));
            }
            if (k % 12 == 0) {
                p.setPen(t.keyBlack);
                p.setFont(t.ui(9, QFont::Bold));
                p.drawText(QRectF(0, y, kKeys - 4, rowHeight()), Qt::AlignRight | Qt::AlignVCenter, keyName(k));
            }
        }
    }
    p.restore();

    if (!c)
        return;
    auto& keys = zone(QRectF(0, kRuler, kKeys, grid.height()));
    keys.press = [this](const QMouseEvent& e) { drag_ = Drag::Keys; audition(keyAt(e.position().y())); update(); };
    keys.move = [this](const QMouseEvent& e) { audition(keyAt(e.position().y())); update(); };
    keys.release = [this](const QMouseEvent&) { drag_ = Drag::None; audition(-1); };
    auto& g = zone(grid);
    bool edge = false;
    const int over = grid.contains(mouse()) ? noteAt(mouse(), &edge) : -1;
    g.cursor = over < 0 ? Qt::CrossCursor : edge ? Qt::SizeHorCursor : Qt::SizeAllCursor;
    g.press = [this](const QMouseEvent& e) { gridPress(e); };
    g.move = [this](const QMouseEvent& e) { gridMove(e); };
    g.release = [this](const QMouseEvent& e) { gridRelease(e); };
    auto& v = zone(lane, "Drag to set how hard each note is hit");
    v.press = [this](const QMouseEvent& e) { merge_ = QString("roll%1").arg(++gesture_); setVelocity(e.position()); };
    v.move = [this](const QMouseEvent& e) { setVelocity(e.position()); };
}

} // namespace freestudio::app
