#include "Panel.hpp"

#include "Theme.hpp"

#include <QPainter>
#include <QPainterPath>

namespace freestudio::app {

Panel::Panel(const QString& title, QWidget* parent) : QFrame(parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(1, 0, 1, 1);
    outer->setSpacing(0);
    auto* head = new QWidget;
    head->setFixedHeight(33);
    header_ = new QHBoxLayout(head);
    header_->setContentsMargins(12, 0, 8, 0);
    header_->setSpacing(6);
    title_ = new QLabel(title);
    subtitle_ = new QLabel;
    subtitle_->setMinimumWidth(10);
    subtitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);   // give way to the chips
    header_->addWidget(title_);
    header_->addSpacing(4);
    header_->addWidget(subtitle_, 1);
    outer->addWidget(head);
    body_ = new QVBoxLayout;
    body_->setContentsMargins(0, 0, 0, 0);
    body_->setSpacing(0);
    outer->addLayout(body_, 1);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, &Panel::restyle);
    restyle();
}

void Panel::restyle()
{
    title_->setFont(theme().ui(12.5, QFont::DemiBold));
    subtitle_->setFont(theme().ui(11.5));
    subtitle_->setStyleSheet("color:" + theme().mute.name());
    update();
}

QPushButton* Panel::addChip(const QString& text, bool checkable, const char* look)
{
    auto* b = new QPushButton(text);
    b->setObjectName(look);
    b->setCheckable(checkable);
    b->setFocusPolicy(Qt::NoFocus);
    b->setCursor(Qt::PointingHandCursor);
    header_->addWidget(b);
    return b;
}

void Panel::paintEvent(QPaintEvent*)
{
    const auto& t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, t.bg2);
    g.setColorAt(1, t.bg1);
    p.setPen(t.line);
    p.setBrush(g);
    p.drawRoundedRect(r, t.radius, t.radius);
    p.drawLine(QPointF(1, 33), QPointF(width() - 1, 33));
}

} // namespace freestudio::app
