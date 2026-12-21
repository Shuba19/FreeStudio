#include "Playlist.hpp"

#include "Panel.hpp"

#include <QButtonGroup>
#include <QColorDialog>
#include <QDragEnterEvent>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cmath>

namespace freestudio::app {

namespace {
constexpr double kHead = 150, kRuler = 22, kTrack = 42;
struct Snap {
    const char* name;
    core::Ticks ticks;
};
constexpr std::array kSnaps{Snap{"Bar", core::kBarTicks}, Snap{"1/2", core::kBarTicks / 2}, Snap{"Beat", core::kPpq},
                            Snap{"Step", core::kStepTicks}};
} // namespace

Playlist::Playlist(Studio& studio, QWidget* parent) : TimeCanvas(parent), s_(studio)
{
    setAcceptDrops(true);
    setMinimumSize(300, 110);
    connect(&s_, &Studio::projectChanged, this, [this] {
        std::erase_if(selected_, [n = static_cast<int>(s_.project().playlist.size())](int i) { return i >= n; });
        update();
    });
    connect(&s_, &Studio::selectionChanged, this, &Surface::update);
    connect(&s_, &Studio::transportChanged, this, &Surface::update);
    connect(&s_, &Studio::tick, this, [this] {
        const double x = s_.songMode() ? std::round(xOf(s_.position())) : -1;
        if (x == lastX_)
            return;
        if (s_.playing() && x > width() - 40 && drag_ == Drag::None)   // follow the song
            scrollTo(scrollX() + laneRect().width() * 0.8, scrollY());
        lastX_ = x;
        update();
    });
}

void Playlist::addChips(Panel& panel)
{
    struct Entry {
        const char* name;
        Tool tool;
        const char* tip;
    };
    auto* group = new QButtonGroup(this);
    for (const auto& e : {Entry{"Paint", Tool::Paint, "Click to place the current pattern, drag clips to move them, right-click to delete"},
                          Entry{"Slice", Tool::Slice, "Click a clip to cut it in two"},
                          Entry{"Select", Tool::Select, "Drag a box around clips. Ctrl+D repeats them, Delete removes them"}}) {
        auto* b = panel.addChip(e.name, true);
        b->setToolTip(e.tip);
        b->setChecked(e.tool == tool_);
        group->addButton(b);
        connect(b, &QPushButton::clicked, this, [this, tool = e.tool] { tool_ = tool; });
    }
    auto* snap = panel.addChip("Snap: Bar");
    connect(snap, &QPushButton::clicked, this, [this, snap] {
        QMenu m(this);
        for (const auto& s : kSnaps)
            m.addAction(s.name, this, [this, s, snap] { snap_ = s.ticks; snap->setText(QString("Snap: ") + s.name); });
        m.exec(snap->mapToGlobal(QPoint(0, snap->height() + 2)));
    });
    auto* add = panel.addChip("+ Track");
    connect(add, &QPushButton::clicked, this, [this] {
        s_.edit("Add track", [](core::Project& p) {
            static constexpr std::array<std::uint32_t, 4> kColors{0x5ec8ff, 0xffb547, 0xa78bfa, 0x7bd88f};
            p.tracks.push_back({"Track " + std::to_string(p.tracks.size() + 1), kColors[p.tracks.size() % kColors.size()], false, false});
        });
    });
    const auto info = [this, &panel] {
        const auto bars = s_.project().songLength() / core::kBarTicks;
        panel.setSubtitle(QString("%1 bars").arg(bars));
    };
    connect(&s_, &Studio::projectChanged, &panel, info);
    info();
}

double Playlist::xOf(double tick) const { return kHead + tick * tickWidth() - scrollX(); }
double Playlist::yOf(int track) const { return kRuler + track * kTrack - scrollY(); }
double Playlist::tickAt(double x) const { return (x - kHead + scrollX()) / tickWidth(); }
int Playlist::trackAt(double y) const { return static_cast<int>(std::floor((y - kRuler + scrollY()) / kTrack)); }
QRectF Playlist::laneRect() const { return {kHead, kRuler, width() - kHead, height() - kRuler}; }

core::Ticks Playlist::snapped(double tick, bool floor) const
{
    const double g = static_cast<double>(snap_);
    return static_cast<core::Ticks>((floor ? std::floor(tick / g) : std::round(tick / g)) * g);
}

QRectF Playlist::clipRect(const core::Clip& c) const
{
    return {xOf(static_cast<double>(c.start)) + 1, yOf(c.track) + 3,
            std::max(6.0, static_cast<double>(s_.project().clipLength(c)) * tickWidth() - 2), kTrack - 6};
}

int Playlist::clipAt(const QPointF& pos, bool* edge) const
{
    const auto& clips = s_.project().playlist;
    for (int i = static_cast<int>(clips.size()) - 1; i >= 0; --i)
        if (const QRectF r = clipRect(clips[static_cast<std::size_t>(i)]); r.contains(pos)) {
            if (edge)
                *edge = pos.x() > r.right() - std::min(9.0, r.width() / 3);
            return i;
        }
    return -1;
}

void Playlist::placePattern(const QPointF& pos)
{
    const auto at = std::max<core::Ticks>(0, snapped(tickAt(pos.x()), true));
    const int track = trackAt(pos.y());
    if (track < 0 || track >= static_cast<int>(s_.project().tracks.size()))
        return;
    const auto& pat = s_.pattern();
    for (const auto& c : s_.project().playlist)   // painting never stacks blocks
        if (c.track == track && c.start < at + pat.length && c.start + s_.project().clipLength(c) > at)
            return;
    s_.edit("Paint clips", [&](core::Project& p) { p.playlist.push_back({pat.id, track, at, pat.length, {}, 0}); }, merge_);
}

void Playlist::slice(const QPointF& pos)
{
    const int i = clipAt(pos, nullptr);
    if (i < 0)
        return;
    const auto c = s_.project().playlist[static_cast<std::size_t>(i)];
    const auto length = s_.project().clipLength(c);
    const auto cut = snapped(tickAt(pos.x()), false) - c.start;
    if (cut <= 0 || cut >= length)
        return;
    s_.edit("Slice clip", [&](core::Project& p) {
        auto& a = p.playlist[static_cast<std::size_t>(i)];
        a.length = cut;
        core::Clip b = c;
        b.start = c.start + cut;
        b.length = length - cut;
        b.offset = c.offset + cut;
        if (const auto* pat = p.pattern(c.patternId); pat && c.sample.empty())
            b.offset %= pat->length;
        p.playlist.push_back(b);
    });
}

void Playlist::press(const QMouseEvent& e)
{
    from_ = e.position();
    merge_ = QString("list%1").arg(++gesture_);
    bool edge = false;
    const int hit = clipAt(from_, &edge);
    if (e.button() == Qt::RightButton) {
        if (hit >= 0 && e.modifiers() & Qt::ShiftModifier) {
            clipMenu(hit, e.globalPosition().toPoint());
            return;
        }
        drag_ = Drag::Erase;
        move(e);
        return;
    }
    if (tool_ == Tool::Slice) {
        slice(from_);
        return;
    }
    if (hit < 0) {
        selected_.clear();
        if (tool_ == Tool::Select || e.modifiers() & Qt::ControlModifier) {
            drag_ = Drag::Select;
            band_ = QRectF(from_, QSizeF());
        } else {
            drag_ = Drag::Paint;
            placePattern(from_);
        }
        return;
    }
    if (!selected_.contains(hit)) {
        if (!(e.modifiers() & Qt::ShiftModifier))
            selected_.clear();
        selected_.insert(hit);
    }
    grabbed_ = hit;
    drag_ = edge ? Drag::Resize : Drag::Move;
    before_ = s_.project().playlist;
    const auto& c = before_[static_cast<std::size_t>(hit)];
    for (std::size_t i = 0; c.sample.empty() && i < s_.project().patterns.size(); ++i)
        if (s_.project().patterns[i].id == c.patternId && static_cast<int>(i) != s_.patternIndex()) {
            s_.selectPattern(static_cast<int>(i));
            break;
        }
    update();
}

void Playlist::move(const QMouseEvent& e)
{
    const QPointF pos = e.position();
    switch (drag_) {
    case Drag::Paint: placePattern(pos); break;
    case Drag::Erase:
        if (const int i = clipAt(pos, nullptr); i >= 0) {
            selected_.clear();
            s_.edit("Delete clips", [&](core::Project& p) { p.playlist.erase(p.playlist.begin() + i); }, merge_);
        }
        break;
    case Drag::Select: {
        band_ = QRectF(from_, pos).normalized();
        selected_.clear();
        for (std::size_t i = 0; i < s_.project().playlist.size(); ++i)
            if (band_.intersects(clipRect(s_.project().playlist[i])))
                selected_.insert(static_cast<int>(i));
        update();
        break;
    }
    case Drag::Move:
    case Drag::Resize: {
        const auto& g = before_[static_cast<std::size_t>(grabbed_)];
        const double dt = (pos.x() - from_.x()) / tickWidth();
        const bool resize = drag_ == Drag::Resize;
        core::Ticks shift = 0;
        int tracks = 0;
        if (resize) {
            const auto length = s_.project().clipLength(g);
            shift = std::max(snapped(static_cast<double>(g.start + length) + dt, false) - g.start, core::kStepTicks) - length;
        } else {
            shift = std::abs(pos.x() - from_.x()) < 4 ? 0 : snapped(static_cast<double>(g.start) + dt, false) - g.start;
            tracks = trackAt(pos.y()) - trackAt(from_.y());
            for (const int i : selected_) {
                const auto& c = before_[static_cast<std::size_t>(i)];
                shift = std::max(shift, -c.start);
                tracks = std::clamp(tracks, -c.track, static_cast<int>(s_.project().tracks.size()) - 1 - c.track);
            }
        }
        s_.edit(resize ? "Resize clips" : "Move clips", [&](core::Project& p) {
            for (const int i : selected_) {
                const auto k = static_cast<std::size_t>(i);
                if (resize) {
                    p.playlist[k].length = std::max(core::kStepTicks, p.clipLength(before_[k]) + shift);
                } else {
                    p.playlist[k].start = before_[k].start + shift;
                    p.playlist[k].track = before_[k].track + tracks;
                }
            }
        }, merge_);
        break;
    }
    case Drag::None: break;
    }
}

void Playlist::zoom(double factor, double x)
{
    const double tick = tickAt(x);
    barWidth_ = std::clamp(barWidth_ * factor, 14.0, 640.0);
    setExtent(static_cast<double>(s_.project().songLength() + 16 * core::kBarTicks) * tickWidth(), 0, laneRect().width(), 1);
    scrollTo(tick * tickWidth() - (x - kHead), scrollY());
    update();
}

void Playlist::keyPressEvent(QKeyEvent* e)
{
    if (e->matches(QKeySequence::SelectAll)) {
        for (std::size_t i = 0; i < s_.project().playlist.size(); ++i)
            selected_.insert(static_cast<int>(i));
        update();
    } else if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && !selected_.empty()) {
        const auto gone = selected_;
        selected_.clear();
        s_.edit("Delete clips", [&](core::Project& p) {
            for (auto it = gone.rbegin(); it != gone.rend(); ++it)
                p.playlist.erase(p.playlist.begin() + *it);
        });
    } else if (e->key() == Qt::Key_D && e->modifiers() & Qt::ControlModifier && !selected_.empty()) {
        std::vector<core::Clip> copy;
        core::Ticks lo = -1, hi = 0;
        for (const int i : selected_) {
            const auto& c = s_.project().playlist[static_cast<std::size_t>(i)];
            copy.push_back(c);
            lo = lo < 0 ? c.start : std::min(lo, c.start);
            hi = std::max(hi, c.start + s_.project().clipLength(c));
        }
        for (auto& c : copy)
            c.start += hi - lo;
        s_.edit("Repeat clips", [&](core::Project& p) { p.playlist.insert(p.playlist.end(), copy.begin(), copy.end()); });
        selected_.clear();
        for (std::size_t i = s_.project().playlist.size() - copy.size(); i < s_.project().playlist.size(); ++i)
            selected_.insert(static_cast<int>(i));
        update();
    } else {
        e->ignore();
    }
}

void Playlist::clipMenu(int index, QPoint at)
{
    QMenu m(this);
    m.addAction("Delete", this, [this, index] {
        selected_.clear();
        s_.edit("Delete clip", [&](core::Project& p) { p.playlist.erase(p.playlist.begin() + index); });
    });
    m.exec(at);
}

void Playlist::trackMenu(int track, QPoint at)
{
    const auto k = static_cast<std::size_t>(track);
    const auto t = s_.project().tracks[k];
    QMenu m(this);
    m.addAction("Rename…", this, [this, k, t] {
        bool ok = false;
        const auto name = QInputDialog::getText(this, "Rename track", "Name", QLineEdit::Normal, qs(t.name), &ok).trimmed();
        if (ok && !name.isEmpty())
            s_.edit("Rename track", [&](core::Project& p) { p.tracks[k].name = name.toStdString(); });
    });
    m.addAction("Colour…", this, [this, k, t] {
        const auto c = QColorDialog::getColor(rgb(t.color), this, "Track colour");
        if (c.isValid())
            s_.edit("Colour track", [&](core::Project& p) { p.tracks[k].color = c.rgb() & 0xFFFFFFu; });
    });
    m.addAction("Delete track", this, [this, track] {
        s_.edit("Delete track", [&](core::Project& p) {
            p.tracks.erase(p.tracks.begin() + track);
            std::erase_if(p.playlist, [&](const core::Clip& c) { return c.track == track; });
            for (auto& c : p.playlist)
                c.track -= c.track > track ? 1 : 0;
        });
    });
    m.exec(at);
}

void Playlist::dragEnterEvent(QDragEnterEvent* e)
{
    if (e->mimeData()->hasFormat(kSampleMime) || e->mimeData()->hasUrls())
        e->acceptProposedAction();
}
void Playlist::dragMoveEvent(QDragMoveEvent* e) { e->acceptProposedAction(); }

void Playlist::dropEvent(QDropEvent* e)
{
    std::string source;
    if (e->mimeData()->hasFormat(kSampleMime))
        source = e->mimeData()->data(kSampleMime).toStdString();
    else if (const auto urls = e->mimeData()->urls(); !urls.isEmpty())
        source = urls.first().toLocalFile().toStdString();
    const auto sample = s_.bank().get(source);
    const int track = trackAt(e->position().y());
    if (!sample || track < 0 || track >= static_cast<int>(s_.project().tracks.size())) {
        Q_EMIT s_.message(sample ? "Drop the sound on a track." : "Only WAV files can go on the playlist.");
        return;
    }
    const auto start = std::max<core::Ticks>(0, snapped(tickAt(e->position().x()), true));
    const auto length = static_cast<core::Ticks>(sample->seconds() * s_.project().tempoBpm / 60.0 * core::kPpq);
    s_.edit("Add audio clip", [&](core::Project& p) {
        p.playlist.push_back({{}, track, start, std::max(core::kStepTicks, length), source, 0});
    });
    e->acceptProposedAction();
}

void Playlist::drawClip(QPainter& p, const core::Clip& c, bool selected)
{
    const auto& t = theme();
    const auto& project = s_.project();
    const QRectF r = clipRect(c);
    if (r.right() < kHead || r.left() > width())
        return;
    const auto& track = project.tracks[static_cast<std::size_t>(c.track)];
    const QColor base = rgb(track.color);
    const bool audio = !c.sample.empty();
    p.save();
    p.setOpacity(track.muted ? 0.4 : 1.0);
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, audio ? mix(t.bg2, base, 0.22) : mix(t.bg1, base, 0.92));
    g.setColorAt(1, audio ? mix(t.bg2, base, 0.12) : mix(t.bg1, base, 0.68));
    p.setPen(QPen(selected ? t.text : audio ? mix(t.bg2, base, 0.5) : base, selected ? 1.6 : 1));
    p.setBrush(g);
    p.drawRoundedRect(r, 6, 6);
    p.setClipRect(r.adjusted(2, 1, -2, -1), Qt::IntersectClip);
    const QColor ink = audio ? base : QColor(8, 10, 14);
    QString label;
    if (audio) {
        label = qs(studio::sampleDisplayName(c.sample));
        if (const auto s = s_.bank().get(c.sample)) {
            p.setPen(QPen(withAlpha(base, 0.6), 1));
            const double secondsPerPixel = 60.0 / project.tempoBpm / core::kPpq / tickWidth();
            const double first = static_cast<double>(c.offset) * tickWidth() * secondsPerPixel;
            const double mid = r.top() + r.height() * 0.62, tall = r.height() * 0.34;
            for (double x = std::max(r.left(), kHead); x < std::min<double>(r.right(), width()); x += 2) {
                const double at = (first + (x - r.left()) * secondsPerPixel) * s->sampleRate;
                const double to = at + 2 * secondsPerPixel * s->sampleRate;
                if (at >= static_cast<double>(s->left.size()))
                    break;
                float peak = 0;   // a few probes per pixel are plenty at this height
                for (int k = 0; k < 12; ++k)
                    if (const auto idx = static_cast<std::size_t>(at + (to - at) * k / 12); idx < s->left.size())
                        peak = std::max(peak, std::abs(s->left[idx]));
                const double h = std::max(0.5, static_cast<double>(peak) * tall);
                p.drawLine(QPointF(x, mid - h), QPointF(x, mid + h));
            }
        }
    } else if (const auto* pat = project.pattern(c.patternId)) {
        label = qs(pat->name);
        int lo = 127, hi = 0;
        std::vector<std::pair<int, const core::Note*>> notes;   // drums get one line per channel
        int row = 0;
        for (const auto& l : pat->lanes) {
            const auto* ch = project.channel(l.channelId);
            for (const auto& n : l.notes) {
                const int y = ch && ch->pianoRoll ? n.key : 60 - row * 2;
                notes.emplace_back(y, &n);
                lo = std::min(lo, y);
                hi = std::max(hi, y);
            }
            ++row;
        }
        const double span = std::max(4, hi - lo), top = r.top() + 16, tall = r.height() - 21;
        const double length = static_cast<double>(project.clipLength(c));
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(ink, 0.5));
        const double pass = static_cast<double>(pat->length);
        for (double base2 = -static_cast<double>(c.offset % pat->length); base2 < length; base2 += pass) {
            if (xOf(static_cast<double>(c.start) + base2 + pass) < kHead || xOf(static_cast<double>(c.start) + base2) > width())
                continue;
            for (const auto& [y, n] : notes)
                p.drawRect(QRectF(xOf(static_cast<double>(c.start) + base2 + static_cast<double>(n->start)) + 1, top + (hi - y) / span * tall,
                                  std::max(1.5, static_cast<double>(n->length) * tickWidth() - 1), 2));
        }
    }
    p.setPen(ink);
    p.setFont(t.ui(10, QFont::Bold));
    p.drawText(QRectF(std::max(r.left(), kHead) + 7, r.top() + 1, r.width() - 10, 15), Qt::AlignVCenter, label);
    p.restore();
}

void Playlist::paint(QPainter& p)
{
    const auto& t = theme();
    const auto& project = s_.project();
    const QRectF lanes = laneRect();
    const int tracks = static_cast<int>(project.tracks.size());
    setExtent(static_cast<double>(project.songLength() + 8 * core::kBarTicks) * tickWidth(), tracks * kTrack, lanes.width(), lanes.height());

    // Lanes and grid
    p.save();
    p.setClipRect(lanes);
    p.setRenderHint(QPainter::Antialiasing, false);
    for (int i = 0; i <= tracks; ++i) {
        p.setPen(mix(t.bg1, t.line, 0.8));
        p.drawLine(QPointF(kHead, yOf(i)), QPointF(width(), yOf(i)));
    }
    const core::Ticks grain = barWidth_ > 90 ? core::kPpq : barWidth_ > 24 ? core::kBarTicks : 4 * core::kBarTicks;
    for (core::Ticks x = static_cast<core::Ticks>(std::max(0.0, tickAt(kHead))) / grain * grain; xOf(static_cast<double>(x)) < width(); x += grain) {
        const double px = xOf(static_cast<double>(x));
        p.setPen(x % (4 * core::kBarTicks) == 0 ? t.line2 : x % core::kBarTicks == 0 ? t.line : mix(t.bg1, t.line, 0.5));
        p.drawLine(QPointF(px, kRuler), QPointF(px, std::min<double>(height(), yOf(tracks))));
    }
    p.setRenderHint(QPainter::Antialiasing);
    for (std::size_t i = 0; i < project.playlist.size(); ++i)
        if (const auto& c = project.playlist[i]; c.track >= 0 && c.track < tracks)
            drawClip(p, c, selected_.contains(static_cast<int>(i)));
    if (project.playlist.empty()) {
        p.setPen(t.mute);
        p.drawText(lanes, Qt::AlignCenter, "Click to place the current pattern");
    }
    if (drag_ == Drag::Select) {
        p.setPen(QPen(t.accent, 1, Qt::DashLine));
        p.setBrush(withAlpha(t.accent, 0.1));
        p.drawRect(band_);
    }
    p.restore();

    // Ruler
    p.fillRect(QRectF(0, 0, width(), kRuler), t.bg1);
    p.save();
    p.setClipRect(QRectF(kHead, 0, lanes.width(), height()));
    const bool region = project.loopEnd > project.loopStart;
    if (region) {
        const QRectF r(xOf(static_cast<double>(project.loopStart)), 0,
                       static_cast<double>(project.loopEnd - project.loopStart) * tickWidth(), kRuler);
        p.fillRect(r, withAlpha(t.accent, s_.loop() ? 0.16 : 0.05));
        p.fillRect(QRectF(r.left(), kRuler, r.width(), height() - kRuler), withAlpha(t.accent, 0.025));
    }
    p.setFont(t.digits(10));
    const int every = barWidth_ > 26 ? 1 : 4;
    for (core::Ticks bar = static_cast<core::Ticks>(std::max(0.0, tickAt(kHead))) / core::kBarTicks / every * every;
         xOf(static_cast<double>(bar * core::kBarTicks)) < width(); bar += every) {
        const double px = xOf(static_cast<double>(bar * core::kBarTicks));
        const bool in = region && bar * core::kBarTicks >= project.loopStart && bar * core::kBarTicks < project.loopEnd;
        p.setPen(t.line);
        p.drawLine(QPointF(px, 5), QPointF(px, kRuler));
        p.setPen(in ? t.accent : t.mute);
        p.drawText(QRectF(px + 5, 0, 60, kRuler), Qt::AlignVCenter, QString::number(bar + 1));
    }
    if (s_.songMode()) {
        const double x = xOf(s_.position());
        p.fillRect(QRectF(x - 3, kRuler, 7, height()), withAlpha(t.accent, 0.12));
        p.fillRect(QRectF(x, 0, 1.6, height()), t.accent);
        p.setPen(Qt::NoPen);
        p.setBrush(t.accent);
        p.drawPolygon(QPolygonF{{x - 6, 0}, {x + 7.5, 0}, {x + 0.8, 9}});
    }
    p.restore();
    p.setPen(t.line);
    p.drawLine(QPointF(0, kRuler), QPointF(width(), kRuler));

    if (lanes.width() > 20) {
        auto& r = zone(QRectF(kHead, 0, lanes.width(), kRuler), "Click to move the playhead, drag to loop a section, double-click to loop the whole song");
        r.press = [this](const QMouseEvent& e) {
            loopFrom_ = std::max<core::Ticks>(0, snapped(tickAt(e.position().x()), false));
            from_ = e.position();
            merge_ = QString("loop%1").arg(++gesture_);
            s_.seek(static_cast<double>(loopFrom_));
            if (!s_.songMode())
                s_.setSongMode(true), s_.seek(static_cast<double>(loopFrom_));
        };
        r.move = [this](const QMouseEvent& e) {
            if (std::abs(e.position().x() - from_.x()) < 6)
                return;
            const auto to = std::max<core::Ticks>(0, snapped(tickAt(e.position().x()), false));
            if (to != loopFrom_)
                s_.edit("Set loop", [&](core::Project& q) {
                    q.loopStart = std::min(loopFrom_, to);
                    q.loopEnd = std::max(loopFrom_, to);
                }, merge_);
        };
        r.doubleClick = [this](const QMouseEvent&) { s_.edit("Clear loop", [](core::Project& q) { q.loopStart = q.loopEnd = 0; }); };
        auto& z = zone(lanes);
        bool edge = false;
        const int over = lanes.contains(mouse()) ? clipAt(mouse(), &edge) : -1;
        z.cursor = tool_ == Tool::Slice ? Qt::SplitHCursor : over < 0 ? Qt::CrossCursor : edge ? Qt::SizeHorCursor : Qt::SizeAllCursor;
        z.press = [this](const QMouseEvent& e) { press(e); };
        z.move = [this](const QMouseEvent& e) { move(e); };
        z.release = [this](const QMouseEvent&) { drag_ = Drag::None; band_ = {}; };
    }

    // Track heads
    p.save();
    p.setClipRect(QRectF(0, kRuler, kHead, lanes.height()));
    p.fillRect(QRectF(0, kRuler, kHead, lanes.height()), t.bg1);
    for (int i = 0; i < tracks; ++i) {
        const auto& tr = project.tracks[static_cast<std::size_t>(i)];
        const double y = yOf(i);
        if (y + kTrack < kRuler || y > height())
            continue;
        p.setPen(mix(t.bg1, t.line, 0.8));
        p.drawLine(QPointF(0, y + kTrack), QPointF(kHead, y + kTrack));
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(rgb(tr.color), tr.muted ? 0.35 : 1));
        p.drawRoundedRect(QRectF(10, y + 11, 4, 20), 2, 2);
        p.setPen(tr.muted ? t.dim : t.text);
        p.setFont(t.ui(12, QFont::DemiBold));
        p.drawText(QRectF(22, y, kHead - 72, kTrack), Qt::AlignVCenter, p.fontMetrics().elidedText(qs(tr.name), Qt::ElideRight, static_cast<int>(kHead) - 74));
        if (y < kRuler - 4)
            continue;
        auto& head = zone(QRectF(0, y, kHead - 48, kTrack), "Right-click to rename, colour or delete the track");
        head.menu = [this, i](QPoint at) { trackMenu(i, at); };
        p.setFont(t.ui(9.5, QFont::Bold));
        const auto k = static_cast<std::size_t>(i);
        button(p, QRectF(kHead - 46, y + 12, 18, 18), "M", tr.muted,
               [this, k] { s_.edit("Mute track", [k](core::Project& q) { q.tracks[k].muted = !q.tracks[k].muted; }); }, "Mute", ButtonLook::Plain, Icon::None, t.gold);
        button(p, QRectF(kHead - 25, y + 12, 18, 18), "S", tr.solo,
               [this, k] { s_.edit("Solo track", [k](core::Project& q) { q.tracks[k].solo = !q.tracks[k].solo; }); }, "Solo");
    }
    p.setPen(t.line);
    p.drawLine(QPointF(kHead, kRuler), QPointF(kHead, height()));
    p.restore();
}

} // namespace freestudio::app
