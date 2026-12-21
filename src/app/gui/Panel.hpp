#pragma once

#include <QBoxLayout>
#include <QFrame>
#include <QLabel>
#include <QPushButton>

namespace freestudio::app {

inline constexpr const char* kSampleMime = "application/x-freestudio-sample";
inline constexpr const char* kPluginMime = "application/x-freestudio-plugin";

/// The rounded card every tool sits in: a title, a subtitle, chips on the right, content below.
class Panel final : public QFrame {
    Q_OBJECT
public:
    explicit Panel(const QString& title, QWidget* parent = nullptr);
    void setTitle(const QString& t) { title_->setText(t); }
    void setSubtitle(const QString& t) { subtitle_->setText(t); }
    void setContent(QWidget* w, int stretch = 1) { body_->addWidget(w, stretch); }
    QPushButton* addChip(const QString& text, bool checkable = false, const char* look = "chip");

protected:
    void paintEvent(QPaintEvent*) override;

private:
    void restyle();
    QLabel* title_;
    QLabel* subtitle_;
    QHBoxLayout* header_;
    QVBoxLayout* body_;
};

} // namespace freestudio::app
