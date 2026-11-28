#include "knob.h"
#include "color.h"
#include "metrics.h"
#include "theme.h"

#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QRadialGradient>
#include <QToolTip>
#include <QWheelEvent>
#include <QtMath>

static constexpr double kStartAngle = 225.0;   // degrees, Qt convention
static constexpr double kSweep      = 270.0;

// ---------------------------------------------------------------------------
// Knob
// ---------------------------------------------------------------------------
Knob::Knob(int lo, int hi, int def, bool bipolar, QString suffix, QWidget* parent)
    : QWidget(parent), m_lo(lo), m_hi(hi), m_def(qBound(lo, def, hi)),
      m_value(qBound(lo, def, hi)), m_bipolar(bipolar), m_suffix(std::move(suffix))
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize Knob::sizeHint() const        { return QSize(bbui::px(42), bbui::px(52)); }
QSize Knob::minimumSizeHint() const { return QSize(bbui::px(34), bbui::px(44)); }

void Knob::setValue(int v)
{
    v = qBound(m_lo, v, m_hi);
    if (v == m_value) return;
    m_value = v;
    update();
    emit valueChanged(v);
}

QString Knob::shownText() const
{
    return m_fmt ? m_fmt(m_value)
                 : QString::number(m_value * m_scale, 'f', m_decimals) + m_suffix;
}

int Knob::stepFor(bool fine) const
{
    const int unit = qMax(1, (m_hi - m_lo) / 100);
    return fine ? unit : unit * 5;
}

void Knob::showValueTip()
{
    // The two-argument overload only: the three-argument form hides the moment
    // the pointer leaves the widget rect, which a vertical drag off a 42x52
    // knob does immediately.
    QToolTip::showText(mapToGlobal(QPoint(width() + 6, 0)), shownText());
}

void Knob::paintEvent(QPaintEvent*)
{
    const Theme& t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const int textH = bbui::px(12);
    const int side  = qMin(width(), height() - textH);
    const QRectF box((width() - side) / 2.0 + 3.5, 2.0, side - 7.0, side - 7.0);
    const QPointF c = box.center();

    const double frac  = (m_hi == m_lo) ? 0.0 : double(m_value - m_lo) / double(m_hi - m_lo);
    const double dfrac = (m_hi == m_lo) ? 0.0 : double(m_def   - m_lo) / double(m_hi - m_lo);
    const bool   atDef = (m_value == m_def);
    const double arcW  = qMax(2.6, box.width() * 0.105);

    // --- calibrated outer scale ticks (-135, 0, +135) ---------------------
    const double tickR0 = box.width() * 0.50 + 1.5;
    const double tickR1 = tickR0 + 2.4;
    const QColor tickCol = bbcolor::mix(t.panel, t.text, 0.36);
    for (int i = 0; i <= 4; ++i) {
        const double aDeg = kStartAngle - kSweep * (i / 4.0);
        const double rad = qDegreesToRadians(aDeg);
        const QPointF u(qCos(rad), -qSin(rad));
        const bool mid = (i == 2);
        p.setPen(QPen(mid ? bbcolor::mix(t.panel, t.text, 0.55) : tickCol, mid ? 1.2 : 0.9,
                      Qt::SolidLine, Qt::RoundCap));
        p.drawLine(c + u * tickR0, c + u * (mid ? tickR1 + 0.6 : tickR1));
    }

    // --- recessed track groove --------------------------------------------
    p.setPen(QPen(t.well, arcW + 1.4, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(box, int(kStartAngle * 16), int(-kSweep * 16));
    QPen track(bbcolor::ensureContrast(t.border, t.panel, 1.7), qMax(1.8, arcW - 0.8),
               Qt::SolidLine, Qt::RoundCap);
    p.setPen(track);
    p.drawArc(box, int(kStartAngle * 16), int(-kSweep * 16));

    // --- luminous value arc -----------------------------------------------
    const QColor acc = m_accent.isValid() ? m_accent : t.accent;
    const QColor arcCol = atDef ? bbcolor::mix(acc, t.panel, 0.50) : acc;
    if (!atDef && (m_hover || m_dragging)) {
        QColor glow = arcCol;
        glow.setAlpha(t.dark ? 55 : 40);
        p.setPen(QPen(glow, arcW + 2.6, Qt::SolidLine, Qt::RoundCap));
        if (m_bipolar) {
            const double from = kStartAngle - kSweep * dfrac;
            const double span = -kSweep * (frac - dfrac);
            p.drawArc(box, int(from * 16), int(qAbs(span) < 0.8 ? (span < 0 ? -13 : 13) : span * 16));
        } else {
            p.drawArc(box, int(kStartAngle * 16), int(-kSweep * qMax(frac, 0.008) * 16));
        }
    }
    QPen fill(arcCol, arcW, Qt::SolidLine, Qt::RoundCap);
    p.setPen(fill);
    if (m_bipolar) {
        const double from = kStartAngle - kSweep * dfrac;
        const double span = -kSweep * (frac - dfrac);
        p.drawArc(box, int(from * 16), int(qAbs(span) < 0.8 ? (span < 0 ? -13 : 13)
                                                            : span * 16));
    } else {
        const double span = -kSweep * qMax(frac, 0.008);
        p.drawArc(box, int(kStartAngle * 16), int(span * 16));
    }

    // --- anodized cap: shadow, metallic chamfer ring, concave face --------
    const double r = box.width() / 2.0 - arcW * 0.95;

    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, t.dark ? 115 : 40));
    p.drawEllipse(c + QPointF(0, r * 0.13), r * 1.03, r * 1.03);

    p.setBrush(bbcolor::nudge(t.header, t.dark ? 12.0 : -8.0));
    p.drawEllipse(c, r, r);

    QRadialGradient g(c.x(), c.y() - r * 0.35, r * 1.65);
    g.setColorAt(0.0,  bbcolor::nudge(t.header, t.dark ? 14.0 : 5.0));
    g.setColorAt(0.55, t.header);
    g.setColorAt(1.0,  bbcolor::nudge(t.header, t.dark ? -10.0 : -7.0));
    p.setBrush(g);
    p.drawEllipse(c, r * 0.89, r * 0.89);

    QPen spec(QColor(255, 255, 255, t.dark ? 42 : 130), qMax(1.0, r * 0.065));
    p.setPen(spec);
    p.setBrush(Qt::NoBrush);
    p.drawArc(QRectF(c.x() - r * 0.80, c.y() - r * 0.80, r * 1.60, r * 1.60),
              int(35 * 16), int(110 * 16));

    if (m_hover || hasFocus() || m_dragging) {
        p.setPen(QPen(acc, 1.1));
        p.drawEllipse(c, r * 0.96, r * 0.96);
    }

    // --- precision indicator line -----------------------------------------
    const double ang = qDegreesToRadians(kStartAngle - kSweep * frac);
    const QPointF dir(qCos(ang), -qSin(ang));
    p.setPen(QPen(atDef ? bbcolor::ensureContrast(t.text, t.header, 3.5) : acc,
                  qMax(1.6, r * 0.16), Qt::SolidLine, Qt::RoundCap));
    p.drawLine(c + dir * (r * 0.28), c + dir * (r * 0.84));

    // --- readout ----------------------------------------------------------
    const QString shown = shownText();
    QFont f = p.font();
    f.setPixelSize(qMax(8, bbui::fs(9)));
    f.setBold(!atDef);
    bbui::makeTabular(f);
    p.setFont(f);
    const QFontMetricsF fm(f);
    p.setPen(atDef ? bbcolor::ensureContrast(t.textDim, t.panel, bbcolor::kTextFloor)
                   : bbcolor::ensureContrast(acc, t.panel, 3.2));
    p.drawText(QRectF(0, height() - textH - 1, width(), textH), Qt::AlignCenter,
               fm.elidedText(shown, Qt::ElideRight, width() - 1.0));
}

void Knob::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton) return;
    m_dragging = true;
    m_fine = e->modifiers() & Qt::ControlModifier;
    setFocus(Qt::MouseFocusReason);
    m_dragStartY = e->position().toPoint().y();
    m_dragStartVal = m_value;
    showValueTip();
}

void Knob::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_dragging) return;
    // Fine control with Ctrl held, as in most mixers - re-anchored the moment
    // the modifier changes, or the accumulated offset is re-scaled under you.
    const bool fine = e->modifiers() & Qt::ControlModifier;
    if (fine != m_fine) {
        m_fine = fine;
        m_dragStartY = e->position().toPoint().y();
        m_dragStartVal = m_value;
    }
    const int dy = m_dragStartY - e->position().toPoint().y();
    const double perPixel = (m_hi - m_lo) / 150.0 * (fine ? 0.25 : 1.0);
    setValue(m_dragStartVal + int(qRound(dy * perPixel)));
    showValueTip();
}

void Knob::mouseReleaseEvent(QMouseEvent*)
{
    m_dragging = false;
    QToolTip::hideText();
}

void Knob::mouseDoubleClickEvent(QMouseEvent*) { setValue(m_def); }

void Knob::wheelEvent(QWheelEvent* e)
{
    const int steps = e->angleDelta().y() / 120;
    setValue(m_value + steps * stepFor(e->modifiers() & Qt::ControlModifier));
    e->accept();
}

void Knob::keyPressEvent(QKeyEvent* e)
{
    const int step = stepFor(e->modifiers() & Qt::ControlModifier);
    switch (e->key()) {
    case Qt::Key_Up:   case Qt::Key_Right: setValue(m_value + step); break;
    case Qt::Key_Down: case Qt::Key_Left:  setValue(m_value - step); break;
    case Qt::Key_PageUp:   setValue(m_value + step * 5); break;
    case Qt::Key_PageDown: setValue(m_value - step * 5); break;
    case Qt::Key_Home: setValue(m_def); break;
    default: QWidget::keyPressEvent(e); return;
    }
    showValueTip();
    e->accept();
}

void Knob::enterEvent(QEnterEvent*) { m_hover = true;  update(); }
void Knob::leaveEvent(QEvent*)      { m_hover = false; update(); }

// ---------------------------------------------------------------------------
// XYPad
// ---------------------------------------------------------------------------
XYPad::XYPad(QWidget* parent) : QWidget(parent)
{
    setCursor(Qt::SizeHorCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize XYPad::sizeHint() const        { return QSize(bbui::px(64), bbui::px(34)); }
QSize XYPad::minimumSizeHint() const { return QSize(bbui::px(48), bbui::px(28)); }

void XYPad::setValues(int x, int y)
{
    x = qBound(-100, x, 100);
    y = 0;      // the engine has never read pan_y; see the header
    if (x == m_x && y == m_y) return;
    m_x = x; m_y = y;
    update();
    emit valuesChanged(m_x, m_y);
}

void XYPad::paintEvent(QPaintEvent*)
{
    const Theme& t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = rect().adjusted(1, 1, -1, -1);
    const bool centred = (m_x == 0);

    p.setPen(Qt::NoPen);
    p.setBrush(t.well);
    p.drawRoundedRect(r, bbui::radWell(), bbui::radWell());

    // Calibrated pan ticks (-100, -50, 0, +50, +100)
    for (int i = 1; i < 4; ++i) {
        const double tx = r.left() + r.width() * (i / 4.0);
        const bool mid = (i == 2);
        p.setPen(QPen(bbcolor::mix(t.well, t.text, mid ? 0.36 : 0.16), mid ? 1.1 : 0.9));
        p.drawLine(QPointF(tx, r.top() + (mid ? 3 : 5)), QPointF(tx, r.bottom() - (mid ? 3 : 5)));
    }
    p.setPen(QPen(bbcolor::mix(t.well, t.text, 0.16), 1.0));
    p.drawLine(QPointF(r.left() + 4, r.center().y()), QPointF(r.right() - 4, r.center().y()));

    const double px_ = r.left() + (m_x + 100) / 200.0 * r.width();

    if (!centred) {
        QColor fill = t.accent;
        fill.setAlpha(135);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        const double x0 = qMin(r.center().x(), px_), x1 = qMax(r.center().x(), px_);
        p.drawRoundedRect(QRectF(x0, r.center().y() - 2.5, x1 - x0, 5), 1.5, 1.5);
    }

    const QColor indCol = centred ? bbcolor::mix(t.well, t.text, 0.55) : t.accent;
    p.setPen(QPen(indCol, 1.6, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(px_, r.top() + 3), QPointF(px_, r.bottom() - 3));
    p.setBrush(indCol);
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(px_, r.center().y()), 3.4, 3.4);

    QFont f = p.font();
    f.setPixelSize(qMax(7, bbui::fs(8)));
    f.setBold(!centred);
    bbui::makeTabular(f);
    p.setFont(f);
    p.setPen(bbcolor::ensureContrast(centred ? t.textDim : t.text, t.well, 3.5));
    const QString lbl = centred ? QStringLiteral("C")
                                : QString::asprintf("%c %d", m_x < 0 ? 'L' : 'R', qAbs(m_x));
    p.drawText(r.adjusted(5, 0, -5, 0), Qt::AlignLeft | Qt::AlignVCenter,
               centred ? QStringLiteral("L") : QString());
    p.drawText(r.adjusted(5, 0, -5, 0), Qt::AlignRight | Qt::AlignVCenter,
               centred ? QStringLiteral("R") : QString());
    p.drawText(r, Qt::AlignCenter, lbl);

    p.setPen(QPen(m_hover || hasFocus() || m_dragging ? t.accent
                  : bbcolor::mix(t.border, t.panel, 0.35), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r, bbui::radWell(), bbui::radWell());
}

void XYPad::applyPos(const QPoint& pt)
{
    const QRectF r = rect().adjusted(1, 1, -1, -1);
    if (r.width() < 2) return;
    setValues(int(qRound((pt.x() - r.left()) / r.width() * 200.0 - 100.0)), 0);
}

void XYPad::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton) return;
    m_dragging = true;
    setFocus(Qt::MouseFocusReason);
    applyPos(e->position().toPoint());
}
void XYPad::mouseMoveEvent(QMouseEvent* e) { if (m_dragging) applyPos(e->position().toPoint()); }
void XYPad::mouseReleaseEvent(QMouseEvent*) { m_dragging = false; }
void XYPad::mouseDoubleClickEvent(QMouseEvent*) { setValues(0, 0); }

void XYPad::keyPressEvent(QKeyEvent* e)
{
    const int step = (e->modifiers() & Qt::ControlModifier) ? 1 : 5;
    switch (e->key()) {
    case Qt::Key_Left:  setValues(m_x - step, 0); break;
    case Qt::Key_Right: setValues(m_x + step, 0); break;
    case Qt::Key_Home:  setValues(0, 0); break;
    default: QWidget::keyPressEvent(e); return;
    }
    e->accept();
}

void XYPad::enterEvent(QEnterEvent*) { m_hover = true;  update(); }
void XYPad::leaveEvent(QEvent*)      { m_hover = false; update(); }

// ---------------------------------------------------------------------------
// Fader
// ---------------------------------------------------------------------------
Fader::Fader(int lo, int hi, int def, QWidget* parent)
    : QWidget(parent), m_lo(lo), m_hi(hi), m_def(qBound(lo, def, hi)),
      m_value(qBound(lo, def, hi))
{
    setCursor(Qt::SizeVerCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover, true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
}

QSize Fader::sizeHint() const        { return QSize(bbui::px(44), bbui::px(200)); }
QSize Fader::minimumSizeHint() const { return QSize(bbui::px(42), bbui::px(90));  }

void Fader::setValue(int v)
{
    v = qBound(m_lo, v, m_hi);
    if (v == m_value) return;
    m_value = v;
    update();
    emit valueChanged(v);
}

QRectF Fader::grooveRect() const
{
    const double x = width() * 0.30;
    const double inset = bbui::travelInset();
    return QRectF(x - 3.5, inset, 7.0, qMax(6.0, height() - inset * 2));
}

QRectF Fader::capRect() const
{
    const QRectF g = grooveRect();
    const double half = bbui::capHalf();
    return QRectF(g.center().x() - bbui::px(13), valueToY(m_value) - half,
                  bbui::px(26), half * 2);
}

double Fader::valueToY(int v) const
{
    const QRectF g = grooveRect();
    const double f = double(v - m_lo) / double(m_hi - m_lo);
    return g.bottom() - f * g.height();
}

int Fader::yToValue(double y) const
{
    const QRectF g = grooveRect();
    const double f = qBound(0.0, (g.bottom() - y) / g.height(), 1.0);
    return int(qRound(m_lo + f * (m_hi - m_lo)));
}

void Fader::showValueTip()
{
    QToolTip::showText(mapToGlobal(QPoint(width() + 6, 0)),
                       QString::asprintf("%+.1f dB", m_value / 10.0));
}

void Fader::paintEvent(QPaintEvent*)
{
    const Theme& t = theme();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF g = grooveRect();

    // --- dB scale ---------------------------------------------------------
    //
    // Five labelled stops rather than two: seven of nine ticks used to be bare
    // 3px dashes floating in the groove with nothing to read them against.
    static const int kTicks[]   = { 120, 60, 0, -60, -120, -200, -300, -400, -600 };
    static const int kLabelled[] = { 120, 0, -120, -300, -600 };
    QFont f = p.font();
    f.setPixelSize(qMax(7, bbui::fs(8)));
    bbui::makeTabular(f);
    p.setFont(f);
    const QFontMetricsF fm(f);
    const QColor tickCol  = bbcolor::mix(t.panel, t.text, 0.34);
    const QColor labelCol = bbcolor::ensureContrast(t.textDim, t.panel, bbcolor::kTextFloor);

    for (int tick : kTicks) {
        if (tick > m_hi || tick < m_lo) continue;
        const double y = valueToY(tick);
        const bool unity = (tick == 0);
        bool labelled = false;
        for (int l : kLabelled) labelled = labelled || (l == tick);

        p.setPen(QPen(unity ? t.accent : tickCol, unity ? 1.5 : 1.0));
        p.drawLine(QPointF(g.right() + 2, y), QPointF(g.right() + (labelled ? 7 : 4), y));
        if (!labelled) continue;
        p.setPen(unity ? t.accent : labelCol);
        const QString s = unity ? QStringLiteral("0") : QString::number(tick / 10);
        // Right-aligned against the fader's own edge, so the column of numbers
        // lines up down the whole console.
        p.drawText(QRectF(g.right() + 8, y - 6, width() - g.right() - 9, 12),
                   Qt::AlignRight | Qt::AlignVCenter, s);
    }

    // --- groove slot ------------------------------------------------------
    p.setPen(QPen(bbcolor::mix(t.border, t.panel, 0.35), 1.0));
    p.setBrush(t.well);
    p.drawRoundedRect(g, bbui::radWell(), bbui::radWell());
    p.setPen(QPen(QColor(0, 0, 0, t.dark ? 90 : 25), 1.0));
    p.drawLine(QPointF(g.left() + 1, g.top() + 1), QPointF(g.left() + 1, g.bottom() - 1));

    const double y = valueToY(m_value);
    QRectF stripe(g.center().x() - 1.4, y, 2.8, g.bottom() - y);
    p.setPen(Qt::NoPen);
    p.setBrush(m_value == m_def ? bbcolor::mix(t.accent, t.well, 0.42) : t.accent);
    p.drawRoundedRect(stripe, 1.4, 1.4);

    // --- sculpted concave studio fader cap -------------------------------
    const QRectF cap = capRect();
    const double rad = bbui::px(3);

    p.setBrush(QColor(0, 0, 0, t.dark ? 118 : 44));
    p.drawRoundedRect(cap.translated(0, 2.0), rad, rad);

    QLinearGradient lg(cap.topLeft(), cap.bottomLeft());
    lg.setColorAt(0.00, bbcolor::nudge(t.header, t.dark ? 20.0 : 8.0));
    lg.setColorAt(0.24, bbcolor::nudge(t.header, t.dark ? 6.0  : 2.0));
    lg.setColorAt(0.50, bbcolor::nudge(t.header, t.dark ? -9.0 : -6.0));
    lg.setColorAt(0.76, bbcolor::nudge(t.header, t.dark ? 4.0  : 1.0));
    lg.setColorAt(1.00, bbcolor::nudge(t.header, t.dark ? -13.0 : -9.0));
    p.setBrush(lg);
    p.setPen(QPen(hasFocus() || m_dragging || m_hover ? t.accent
                  : bbcolor::nudge(t.border, t.dark ? 8.0 : -6.0), 1.0));
    p.drawRoundedRect(cap, rad, rad);

    // Twin grip seams + precision unity hairline
    p.setPen(QPen(QColor(0, 0, 0, t.dark ? 85 : 35), 1.0));
    for (double o : { -3.5, 3.5 })
        p.drawLine(QPointF(cap.left() + 4, cap.center().y() + o),
                   QPointF(cap.right() - 4, cap.center().y() + o));
    p.setPen(QPen(m_value == m_def ? t.accent
                                   : bbcolor::ensureContrast(t.text, t.header, 3.4), 1.7,
                  Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(cap.left() + 3, cap.center().y()),
               QPointF(cap.right() - 3, cap.center().y()));
}

void Fader::mousePressEvent(QMouseEvent* e)
{
    setFocus(Qt::MouseFocusReason);
    // Middle-click keeps the old absolute jump. A left press used to slam the
    // level to wherever it landed, so a mis-click 2px from the bottom was an
    // instant -60 dB on a live mix.
    if (e->button() == Qt::MiddleButton) {
        setValue(yToValue(e->position().y()));
        return;
    }
    if (e->button() != Qt::LeftButton) return;

    const QRectF cap = capRect();
    m_dragging = true;
    m_fine = (e->modifiers() & Qt::ControlModifier);
    if (!cap.adjusted(-4, -4, 4, 4).contains(e->position())) {
        // Off the cap: page toward the click rather than jumping to it.
        const int page = qMax(1, (m_hi - m_lo) / 20);
        setValue(m_value + (e->position().y() < cap.center().y() ? page : -page));
    }
    m_dragStartY = int(e->position().y());
    m_dragStartVal = m_value;
    showValueTip();
}

void Fader::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_dragging) return;
    // Anchored, like Knob. The old form was `m_value + (target - m_value) / 4`
    // in integers, so inside three raw units the quotient was 0 and fine drag
    // stopped moving altogether - the opposite of fine control.
    //
    // Re-anchor when Ctrl goes down or up part-way through a drag: the offset
    // is measured from the anchor, so changing the scale without moving the
    // anchor re-scales everything accumulated so far and jumps a live fader.
    const bool fine = e->modifiers() & Qt::ControlModifier;
    if (fine != m_fine) {
        m_fine = fine;
        m_dragStartY = int(e->position().y());
        m_dragStartVal = m_value;
    }
    const double dy = m_dragStartY - e->position().y();
    const double perPixel = double(m_hi - m_lo) / qMax(1.0, grooveRect().height())
                          * (fine ? 0.25 : 1.0);
    setValue(m_dragStartVal + int(qRound(dy * perPixel)));
    showValueTip();
}

void Fader::mouseReleaseEvent(QMouseEvent*)
{
    m_dragging = false;
    QToolTip::hideText();
    update();
}

// Double-click snaps back to unity.
void Fader::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton) return;
    m_dragging = false;
    setValue(m_def);
}

void Fader::wheelEvent(QWheelEvent* e)
{
    // Only once deliberately focused, so a stray scroll cannot move the mix.
    if (!hasFocus()) { e->ignore(); return; }
    const int steps = e->angleDelta().y() / 120;
    setValue(m_value + steps * ((e->modifiers() & Qt::ControlModifier) ? 1 : 10));
    e->accept();
}

void Fader::keyPressEvent(QKeyEvent* e)
{
    // The same increment the wheel uses: 1.0 dB, or 0.1 dB with Ctrl.
    const int step = (e->modifiers() & Qt::ControlModifier) ? 1 : 10;
    switch (e->key()) {
    case Qt::Key_Up:       setValue(m_value + step); break;
    case Qt::Key_Down:     setValue(m_value - step); break;
    case Qt::Key_PageUp:   setValue(m_value + step * 5); break;
    case Qt::Key_PageDown: setValue(m_value - step * 5); break;
    case Qt::Key_Home:     setValue(m_def); break;
    case Qt::Key_End:      setValue(m_lo); break;
    default: QWidget::keyPressEvent(e); return;
    }
    showValueTip();
    e->accept();
}

void Fader::enterEvent(QEnterEvent*) { m_hover = true;  update(); }
void Fader::leaveEvent(QEvent*)      { m_hover = false; update(); }
