#pragma once

#include "Studio.hpp"
#include "Surface.hpp"

#include <array>
#include <functional>

class QMenu;

namespace freestudio::app {

/// Transport buttons, position, tempo and swing, the pattern picker, and the output scope.
class TransportBar final : public Surface {
    Q_OBJECT
public:
    explicit TransportBar(Studio& studio, QWidget* parent = nullptr);
    [[nodiscard]] QSize sizeHint() const override { return {780, 52}; }
    /// Fills the menu that picks, adds, renames and removes patterns.
    static void fillPatternMenu(QMenu& menu, Studio& studio, QWidget* parent);

protected:
    void paint(QPainter& p) override;

private:
    void refresh();
    Studio& s_;
    std::array<float, 96> scope_{};
    std::size_t scopeAt_ = 0;
    qint64 shownTick_ = -1;
    bool scopeQuiet_ = true;
};

/// Save state, audio, MIDI and the last message.
class StatusBar final : public Surface {
    Q_OBJECT
public:
    explicit StatusBar(Studio& studio, QWidget* parent = nullptr);
    std::function<void()> openAudioSettings;

protected:
    void paint(QPainter& p) override;

private:
    Studio& s_;
    QString message_;
    QElapsedTimer messageAge_;
    int ticks_ = 0;
};

} // namespace freestudio::app
