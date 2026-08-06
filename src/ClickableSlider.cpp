#include "ClickableSlider.h"

#include <QMouseEvent>
#include <QtGlobal>

void ClickableSlider::jumpToPos(const QPoint &pos)
{
    double ratio = (orientation() == Qt::Horizontal)
                       ? double(pos.x()) / qMax(1, width())
                       : 1.0 - double(pos.y()) / qMax(1, height());
    ratio = qBound(0.0, ratio, 1.0);
    int val = minimum() + qRound(ratio * (maximum() - minimum()));
    setValue(val);
    emit sliderMoved(val);
}

void ClickableSlider::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_dragging = true;
        emit sliderPressed();
        jumpToPos(event->pos());
        event->accept();
        return;
    }
    QSlider::mousePressEvent(event);
}

void ClickableSlider::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragging) {
        jumpToPos(event->pos());
        event->accept();
        return;
    }
    QSlider::mouseMoveEvent(event);
}

void ClickableSlider::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragging) {
        m_dragging = false;
        emit sliderReleased();
        event->accept();
        return;
    }
    QSlider::mouseReleaseEvent(event);
}
