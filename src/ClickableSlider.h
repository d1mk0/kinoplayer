#pragma once

#include <QSlider>

// QSlider по умолчанию при клике мимо ползунка просто листает на page-step,
// а не прыгает в точку клика. Тут — честный прыжок в любую точку по клику + драг.
class ClickableSlider : public QSlider
{
    Q_OBJECT
public:
    using QSlider::QSlider;

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void jumpToPos(const QPoint &pos);
    bool m_dragging = false;
};
