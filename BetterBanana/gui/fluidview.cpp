// betterbanana GUI - Unified frosted-glass header & Flow Stage host.
#include "fluidview.h"
#include "color.h"
#include "flowstage.h"
#include "theme.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <functional>

using namespace bb;

namespace {

inline QColor fvAlpha(QColor c, int a) { c.setAlpha(a); return c; }

void drawSparkleGlyph(QPainter& p, const QPointF& c, qreal r, const QColor& col)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath sp;
    sp.moveTo(c.x(), c.y() - r);
    sp.lineTo(c.x() + r * 0.28, c.y() - r * 0.28);
    sp.lineTo(c.x() + r, c.y());
    sp.lineTo(c.x() + r * 0.28, c.y() + r * 0.28);
    sp.lineTo(c.x(), c.y() + r);
    sp.lineTo(c.x() - r * 0.28, c.y() + r * 0.28);
    sp.lineTo(c.x() - r, c.y());
    sp.lineTo(c.x() - r * 0.28, c.y() - r * 0.28);
    sp.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(col);
    p.drawPath(sp);
    p.restore();
}

class VocalCtaButton : public QPushButton {
public:
    using QPushButton::QPushButton;
protected:
    void paintEvent(QPaintEvent* e) override
    {
        QPushButton::paintEvent(e);
        QPainter p(this);
        const Theme& t = theme();
        drawSparkleGlyph(p, QPointF(19.0, height() * 0.5), 6.2,
                         isChecked() ? onFill(t.accent) : t.text);
    }
};

class DotsMenuButton : public QPushButton {
public:
    explicit DotsMenuButton(QWidget* parent = nullptr) : QPushButton(parent) {}
protected:
    void paintEvent(QPaintEvent* e) override
    {
        QPushButton::paintEvent(e);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(fvAlpha(theme().text, 225));
        const qreal cx = width() * 0.5, cy = height() * 0.5;
        for (int i = -1; i <= 1; ++i)
            p.drawEllipse(QPointF(cx + i * 5.0, cy), 1.45, 1.45);
    }
};

} // namespace

// ===========================================================================
// ThemePillButton — frosted theme selector capsule with 3 palette swatches
// ===========================================================================
class ThemePillButton : public QPushButton {
public:
    explicit ThemePillButton(QWidget* parent = nullptr) : QPushButton(parent)
    {
        setFixedHeight(36);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setToolTip("Switch visual theme (click for menu, scroll wheel to cycle)");
    }

    std::function<void(int)> onStep;

    QSize sizeHint() const override
    {
        QFont f = font();
        f.setPixelSize(11.5);
        f.setWeight(QFont::Medium);
        const int w = QFontMetrics(f).horizontalAdvance(theme().name) + 64;
        return QSize(std::clamp(w, 128, 192), 36);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const Theme& t = theme();
        const bool hov = underMouse();
        const QRectF r(0.5, 0.5, width() - 1.0, height() - 1.0);
        p.setPen(QPen(fvAlpha(t.border, hov ? 210 : (t.dark ? 115 : 165)), 1.0));
        p.setBrush(fvAlpha(t.panelAlt, hov ? (t.dark ? 230 : 245) : (t.dark ? 200 : 225)));
        p.drawRoundedRect(r, 18.0, 18.0);

        // 3 mini palette dots
        const QColor dots[3] = { t.meterHigh, t.busA, t.eqOn };
        const qreal cy = r.center().y();
        for (int i = 0; i < 3; ++i) {
            p.setPen(QPen(t.panelAlt, 1.0));
            p.setBrush(dots[i]);
            p.drawEllipse(QPointF(15.0 + i * 6.0, cy), 4.0, 4.0);
        }

        // Active theme name
        QFont f = font();
        f.setPixelSize(11.5);
        f.setWeight(QFont::Medium);
        p.setFont(f);
        const qreal textLeft = 36.0;
        const qreal textW = std::max(10.0, width() - textLeft - 20.0);
        const QString elided = QFontMetrics(f).elidedText(t.name, Qt::ElideRight, int(textW));
        p.setPen(t.text);
        p.drawText(QRectF(textLeft, 0.0, textW, height()), Qt::AlignVCenter | Qt::AlignLeft, elided);

        // Downward chevron
        const qreal ax = width() - 12.0;
        const qreal ay = cy - 1.5;
        QPainterPath tri;
        tri.moveTo(ax - 3.0, ay);
        tri.lineTo(ax + 3.0, ay);
        tri.lineTo(ax, ay + 3.8);
        tri.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(fvAlpha(dimOn(t, t.panelAlt), hov ? 245 : 195));
        p.drawPath(tri);
    }

    void wheelEvent(QWheelEvent* e) override
    {
        if (e->angleDelta().y() != 0 && onStep) {
            onStep(e->angleDelta().y() > 0 ? -1 : 1);
            e->accept();
            return;
        }
        QPushButton::wheelEvent(e);
    }
};

// ===========================================================================
// FlowNavPillBar — concentric custom-painted navigation pills (zero focus rect)
// ===========================================================================
class FlowNavPillBar : public QWidget {
public:
    explicit FlowNavPillBar(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setFixedHeight(36);
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    void setDeckChecked(bool on)
    {
        if (m_deckOn != on) { m_deckOn = on; update(); }
    }

    QSize sizeHint() const override { return QSize(348, 36); }
    QSize minimumSizeHint() const override { return QSize(320, 36); }

    std::function<void()>     onApps;
    std::function<void(bool)> onDeck;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const Theme& t = theme();
        const QColor dim = dimOn(t, t.panelAlt);

        const QRectF tray(0.5, 0.5, width() - 1.0, height() - 1.0);
        p.setPen(QPen(fvAlpha(t.border, t.dark ? 115 : 165), 1.0));
        p.setBrush(fvAlpha(t.panelAlt, t.dark ? 205 : 225));
        p.drawRoundedRect(tray, 18.0, 18.0);

        static const char* const kItems[3] = { "Flow Stage", "App Router", "Tape Deck" };
        const double innerW = width() - 8.0;
        const double segW = innerW / 3.0;

        QFont f = font();
        f.setPixelSize(12);

        for (int i = 0; i < 3; ++i) {
            const QRectF pill(4.0 + i * segW, 4.0, segW, height() - 8.0);
            const bool active = (i == 0);
            const bool deckActive = (i == 2 && m_deckOn);
            const bool hovered = (i == m_hoverIdx);

            if (active || deckActive || hovered) {
                p.setPen(Qt::NoPen);
                if (active) {
                    p.setBrush(fvAlpha(t.text, t.dark ? 36 : 26));
                    p.drawRoundedRect(pill, 14.0, 14.0);
                    p.setPen(QPen(fvAlpha(t.text, t.dark ? 54 : 52), 1.0));
                    p.setBrush(Qt::NoBrush);
                    p.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 13.5, 13.5);
                } else if (deckActive) {
                    p.setBrush(fvAlpha(t.busA, 58));
                    p.drawRoundedRect(pill, 14.0, 14.0);
                    p.setPen(QPen(fvAlpha(t.busA, 155), 1.0));
                    p.setBrush(Qt::NoBrush);
                    p.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 13.5, 13.5);
                } else {
                    p.setBrush(fvAlpha(t.text, 18));
                    p.drawRoundedRect(pill, 14.0, 14.0);
                }
            }

            f.setWeight((active || deckActive) ? QFont::DemiBold : QFont::Medium);
            p.setFont(f);
            p.setPen(active ? t.text
                            : (deckActive ? (t.dark ? t.busA.lighter(120) : t.busA.darker(135))
                                          : (hovered ? t.text : dim)));
            p.drawText(pill, Qt::AlignCenter, QString::fromUtf8(kItems[i]));
        }
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        const double segW = std::max(1.0, (width() - 8.0) / 3.0);
        int idx = int((e->position().x() - 4.0) / segW);
        if (idx < 0 || idx >= 3) idx = -1;
        if (idx != m_hoverIdx) {
            m_hoverIdx = idx;
            setCursor(idx >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }

    void leaveEvent(QEvent*) override { m_hoverIdx = -1; update(); }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton) return;
        const double segW = std::max(1.0, (width() - 8.0) / 3.0);
        const int idx = std::clamp(int((e->position().x() - 4.0) / segW), 0, 2);
        if (idx == 1 && onApps) {
            onApps();
        } else if (idx == 2) {
            m_deckOn = !m_deckOn;
            update();
            if (onDeck) onDeck(m_deckOn);
        }
    }

private:
    bool m_deckOn = false;
    int  m_hoverIdx = -1;
};

// ===========================================================================
// FluidStudioView
// ===========================================================================
FluidStudioView::FluidStudioView(Shared* shm, QWidget* parent)
    : QWidget(parent), m_shm(shm)
{
    setObjectName("fluidStudio");

    QSettings st("betterbanana", "gui");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Unified Frosted Glass Top Header Bar (58px)
    auto* hdrBar = new QWidget(this);
    hdrBar->setFixedHeight(58);
    auto* topBar = new QHBoxLayout(hdrBar);
    topBar->setContentsMargins(20, 10, 20, 10);
    topBar->setSpacing(10);

    m_brandBadge = new QPushButton("B", hdrBar);
    m_brandBadge->setFixedSize(28, 28);
    m_brandBadge->setFocusPolicy(Qt::NoFocus);
    m_brandBadge->setCursor(Qt::PointingHandCursor);
    connect(m_brandBadge, &QPushButton::clicked, this, [this] {
        emit studioMenuRequested(m_brandBadge->mapToGlobal(QPoint(0, m_brandBadge->height() + 4)));
    });
    topBar->addWidget(m_brandBadge);

    m_brandBtn = new QPushButton("BetterBanana", hdrBar);
    m_brandBtn->setFixedHeight(32);
    m_brandBtn->setFlat(true);
    m_brandBtn->setFocusPolicy(Qt::NoFocus);
    m_brandBtn->setCursor(Qt::PointingHandCursor);
    connect(m_brandBtn, &QPushButton::clicked, this, [this] {
        emit studioMenuRequested(m_brandBtn->mapToGlobal(QPoint(0, m_brandBtn->height() + 4)));
    });
    topBar->addWidget(m_brandBtn);

    m_engineBadge = new QPushButton("\u25CF 48 kHz \u00B7 Live", hdrBar);
    m_engineBadge->setFixedHeight(26);
    m_engineBadge->setFocusPolicy(Qt::NoFocus);
    m_engineBadge->setCursor(Qt::PointingHandCursor);
    m_engineBadge->setToolTip("Audio engine status (click for Studio Menu)");
    connect(m_engineBadge, &QPushButton::clicked, this, [this] {
        emit studioMenuRequested(m_engineBadge->mapToGlobal(QPoint(0, m_engineBadge->height() + 4)));
    });
    topBar->addWidget(m_engineBadge);

    m_menuBtn = new DotsMenuButton(hdrBar);
    m_menuBtn->setFixedSize(28, 28);
    m_menuBtn->setFocusPolicy(Qt::NoFocus);
    m_menuBtn->setCursor(Qt::PointingHandCursor);
    m_menuBtn->setToolTip("Studio Menu (Themes, Classic Console, Stream, Duck, Align, Diagnose, Presets...)");
    connect(m_menuBtn, &QPushButton::clicked, this, [this] {
        emit studioMenuRequested(m_menuBtn->mapToGlobal(QPoint(0, m_menuBtn->height() + 4)));
    });
    topBar->addWidget(m_menuBtn);

    topBar->addStretch(1);

    m_navBar = new FlowNavPillBar(hdrBar);
    m_navBar->setDeckChecked(st.value("view/fluidRecorder", false).toBool());
    m_navBar->onApps = [this] { emit openAppsRequested(); };
    m_navBar->onDeck = [this](bool on) { emit toggleRecorderRequested(on); };
    topBar->addWidget(m_navBar);

    topBar->addStretch(1);

    m_themeBtn = new ThemePillButton(hdrBar);
    connect(m_themeBtn, &QPushButton::clicked, this, [this] {
        emit themeMenuRequested(m_themeBtn->mapToGlobal(QPoint(0, m_themeBtn->height() + 4)));
    });
    m_themeBtn->onStep = [this](int delta) { emit themeStepRequested(delta); };
    topBar->addWidget(m_themeBtn);

    m_vocalBtn = new VocalCtaButton("   Vocal Studio: Singing", hdrBar);
    m_vocalBtn->setCheckable(true);
    m_vocalBtn->setChecked(false);
    m_vocalBtn->setFixedHeight(36);
    m_vocalBtn->setFocusPolicy(Qt::NoFocus);
    m_vocalBtn->setCursor(Qt::PointingHandCursor);
    m_vocalBtn->setToolTip("Click to start or stop the real-time LV2 vocal chain");
    connect(m_vocalBtn, &QPushButton::clicked, this, [this] {
        emit toggleVocalRequested(!m_vocalRunning);
    });
    topBar->addWidget(m_vocalBtn);

    root->addWidget(hdrBar);

    // Main Flow Stage Canvas
    m_flowStage = new FlowStageWidget(m_shm, this);
    connect(m_flowStage, &FlowStageWidget::stripEqRequested,           this, &FluidStudioView::stripEqRequested);
    connect(m_flowStage, &FlowStageWidget::stripFxRequested,           this, &FluidStudioView::stripFxRequested);
    connect(m_flowStage, &FlowStageWidget::stripDeviceChanged,         this, &FluidStudioView::stripDeviceChanged);
    connect(m_flowStage, &FlowStageWidget::stripAnalyzeRequested,      this, &FluidStudioView::stripAnalyzeRequested);
    connect(m_flowStage, &FlowStageWidget::busEqRequested,             this, &FluidStudioView::busEqRequested);
    connect(m_flowStage, &FlowStageWidget::busDeviceChanged,           this, &FluidStudioView::busDeviceChanged);
    connect(m_flowStage, &FlowStageWidget::openFullVocalDialogRequested, this, &FluidStudioView::openFullVocalDialogRequested);
    connect(m_flowStage, &FlowStageWidget::toggleVocalRequested,       this, &FluidStudioView::toggleVocalRequested);
    connect(m_flowStage, &FlowStageWidget::vocalBadgeChanged,          this,
            [this](const QString& p, const QString& s, bool r) { updateVocalCtaText(p, s, r); });
    connect(m_flowStage, &FlowStageWidget::statusMessage, this, &FluidStudioView::showToast);
    root->addWidget(m_flowStage, 1);

    m_toastLbl = new QLabel(this);
    m_toastLbl->setVisible(false);
    m_toastLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_toastTimer = new QTimer(this);
    m_toastTimer->setSingleShot(true);
    connect(m_toastTimer, &QTimer::timeout, m_toastLbl, &QWidget::hide);

    applyThemeStyles();
    updateVocalCtaText(m_flowStage->activeVocalPreset(), m_flowStage->activeVocalKey(), m_vocalRunning);
}

void FluidStudioView::applyThemeStyles()
{
    const Theme& t = theme();
    const QColor cWarm = t.meterHigh;
    const QColor cMid  = t.eqOn;
    const QColor cEnd  = t.accent;
    const QColor onAcc = onFill(cEnd);
    const QColor hovBg = bbcolor::nudge(t.panelAlt, t.dark ? 6.0 : -4.0);

    if (m_brandBadge) {
        m_brandBadge->setStyleSheet(QString(
            "QPushButton { background: qlineargradient(x1:0, y1:0, x2:1, y2:1, "
            "stop:0 %1, stop:0.55 %2, stop:1 %3); "
            "color: %4; border: none; border-radius: 8px; font-size: 14px; font-weight: 800; outline: none; }")
            .arg(cWarm.name(QColor::HexRgb), cMid.name(QColor::HexRgb),
                 cEnd.name(QColor::HexRgb), onFill(cMid).name(QColor::HexRgb)));
    }
    if (m_brandBtn) {
        m_brandBtn->setStyleSheet(QString(
            "QPushButton { background: transparent; color: %1; border: none; "
            "font-size: 15px; font-weight: 600; padding: 0 4px; outline: none; }"
            "QPushButton:hover { color: %2; }")
            .arg(t.text.name(QColor::HexRgb), cEnd.name(QColor::HexRgb)));
    }
    if (m_engineBadge) {
        const QColor liveFg = bbcolor::ensureContrast(t.busA, t.well, bbcolor::kTextFloor);
        m_engineBadge->setStyleSheet(QString(
            "QPushButton { background: %1; color: %2; "
            "border: 1px solid %3; border-radius: 13px; "
            "padding: 2px 10px; font-size: 11px; font-weight: 600; outline: none; }")
            .arg(fvAlpha(t.well, 210).name(QColor::HexArgb),
                 liveFg.name(QColor::HexRgb),
                 fvAlpha(t.busA, 110).name(QColor::HexArgb)));
    }
    if (m_menuBtn) {
        m_menuBtn->setStyleSheet(QString(
            "QPushButton { background: %1; border: 1px solid %2; border-radius: 14px; outline: none; }"
            "QPushButton:hover { background: %3; }")
            .arg(fvAlpha(t.panelAlt, 200).name(QColor::HexArgb),
                 fvAlpha(t.border, 150).name(QColor::HexArgb),
                 hovBg.name(QColor::HexRgb)));
    }
    if (m_vocalBtn) {
        m_vocalBtn->setStyleSheet(QString(
            "QPushButton { background: %1; color: %2; border: 1px solid %3; "
            "border-radius: 18px; padding: 6px 16px 6px 28px; font-size: 12px; font-weight: 600; outline: none; }"
            "QPushButton:hover { background: %4; }"
            "QPushButton:checked { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %5, stop:0.55 %6, stop:1 %7); "
            "color: %8; border: 1px solid %9; }")
            .arg(fvAlpha(t.panelAlt, t.dark ? 200 : 225).name(QColor::HexArgb),
                 t.text.name(QColor::HexRgb),
                 fvAlpha(t.border, t.dark ? 130 : 180).name(QColor::HexArgb),
                 hovBg.name(QColor::HexRgb),
                 cWarm.name(QColor::HexRgb),
                 cMid.name(QColor::HexRgb),
                 cEnd.name(QColor::HexRgb),
                 onAcc.name(QColor::HexRgb),
                 fvAlpha(t.text, 150).name(QColor::HexArgb)));
    }
    if (m_toastLbl) {
        const QColor toastFg = bbcolor::ensureContrast(t.busA, t.panelAlt, bbcolor::kTextFloor);
        m_toastLbl->setStyleSheet(QString(
            "background: %1; color: %2; border: 1px solid %3; border-radius: 14px; "
            "padding: 6px 16px; font-size: 11.5px; font-weight: 500;")
            .arg(fvAlpha(t.panelAlt, 235).name(QColor::HexArgb),
                 toastFg.name(QColor::HexRgb),
                 fvAlpha(t.busA, 145).name(QColor::HexArgb)));
    }
    if (m_themeBtn) {
        m_themeBtn->updateGeometry();
        m_themeBtn->update();
    }
    if (m_navBar) m_navBar->update();
    if (m_flowStage) m_flowStage->applyThemeStyles();
    update();
}

void FluidStudioView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const Theme& t = theme();
    QLinearGradient bg(0, 0, width() * 0.25, height());
    bg.setColorAt(0.0,  bbcolor::nudge(t.bg, t.dark ? 3.5 : 1.5));
    bg.setColorAt(0.45, t.bg);
    bg.setColorAt(1.0,  bbcolor::nudge(t.bg, t.dark ? -2.0 : -2.5));
    p.fillRect(rect(), bg);

    p.setPen(QPen(fvAlpha(t.border, t.dark ? 110 : 160), 1.0));
    p.drawLine(QPointF(0, 57.5), QPointF(width(), 57.5));
}

void FluidStudioView::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    repositionToast();
}

void FluidStudioView::repositionToast()
{
    if (!m_toastLbl || !m_toastLbl->isVisible()) return;
    m_toastLbl->adjustSize();
    const int x = (width() - m_toastLbl->width()) / 2;
    m_toastLbl->move(std::max(16, x), 64);
    m_toastLbl->raise();
}

void FluidStudioView::setRecorderButtonChecked(bool on)
{
    if (m_navBar) m_navBar->setDeckChecked(on);
}

void FluidStudioView::updateVocalCtaText(const QString& preset, const QString& shortScale, bool running)
{
    if (!m_vocalBtn) return;
    QString pShort = preset;
    if (pShort.startsWith("Studio Singing", Qt::CaseInsensitive)) pShort = QStringLiteral("Singing");
    else if (pShort.startsWith("Broadcast", Qt::CaseInsensitive)) pShort = QStringLiteral("Broadcast");
    else if (pShort.startsWith("Close", Qt::CaseInsensitive))     pShort = QStringLiteral("Warm");
    pShort.replace('&', QStringLiteral("&&"));
    m_vocalBtn->setText(running
        ? QString("   Vocal Studio: %1 (%2)").arg(pShort, shortScale)
        : QString("   Vocal Studio: Off (%1)").arg(shortScale));
    QSignalBlocker b(m_vocalBtn);
    m_vocalBtn->setChecked(running);
}

void FluidStudioView::setDeviceChoices(const QVector<QPair<QString, QString>>& sources,
                                       const QVector<QPair<QString, QString>>& sinks,
                                       const QString hwIn[kHwStrips],
                                       const QString busOut[kPhysBuses])
{
    if (m_flowStage) m_flowStage->setDeviceChoices(sources, sinks, hwIn, busOut);
}

void FluidStudioView::setCurrentDevices(const QString hwIn[kHwStrips],
                                        const QString busOut[kPhysBuses])
{
    if (m_flowStage) m_flowStage->setCurrentDevices(hwIn, busOut);
}

void FluidStudioView::setVocalState(bool running, bool busy)
{
    m_vocalRunning = running;
    m_vocalBusy = busy;
    if (m_flowStage) {
        m_flowStage->setVocalState(running, busy);
        updateVocalCtaText(m_flowStage->activeVocalPreset(), m_flowStage->activeVocalKey(), running);
    }
}

void FluidStudioView::refreshVocalState()
{
    if (m_flowStage) m_flowStage->refreshVocalState();
}

void FluidStudioView::syncFromShm()
{
    if (m_flowStage) m_flowStage->syncFromShm();
}

void FluidStudioView::showToast(const QString& text, int ms)
{
    if (!m_toastLbl || !m_toastTimer) return;
    if (text.isEmpty()) {
        m_toastTimer->stop();
        m_toastLbl->hide();
        return;
    }
    m_toastLbl->setText(text);
    m_toastLbl->setVisible(true);
    repositionToast();
    if (ms > 0) m_toastTimer->start(ms);
}

void FluidStudioView::tick(bool engineLive)
{
    if (m_engineBadge) {
        const QString txt = engineLive
            ? QString("\u25CF %1 kHz \u00B7 Live")
                  .arg(m_shm->samplerate.load(std::memory_order_relaxed) / 1000.0, 0, 'f', 0)
            : QStringLiteral("\u25CB Offline");
        if (m_engineBadge->text() != txt) m_engineBadge->setText(txt);
    }
    if (m_flowStage) m_flowStage->tick(engineLive);
}
