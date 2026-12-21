#pragma once

#include "Studio.hpp"
#include "Surface.hpp"

#include <array>

namespace freestudio::app {

/// Twelve strips: master, nine inserts and the reverb and delay buses.
class Mixer final : public Surface {
    Q_OBJECT
public:
    explicit Mixer(Studio& studio, QWidget* parent = nullptr);

protected:
    void paint(QPainter& p) override;
    void paintOverlay(QPainter& p) override;

private:
    void strip(QPainter& p, int index, const QRectF& r);
    [[nodiscard]] QRectF stripRect(int index) const;
    void refresh();
    void resizeToFit();

    Studio& s_;
    int shown_ = -1;   ///< The selection the view last scrolled to.
    struct Meter {
        float level[2]{}, hold[2]{};
        int age[2]{};
    };
    std::array<Meter, core::kMaxInserts> meters_{};
};

} // namespace freestudio::app
