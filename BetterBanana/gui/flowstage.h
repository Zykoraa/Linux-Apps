// betterbanana GUI - Living Flow Stage view (translucent liquid glass + live routing ribbons).
#pragma once

#include "../common/protocol.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QPair>
#include <QPoint>
#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;
class QPaintEvent;
class QPushButton;
class QComboBox;
class QTimer;

class FlowSourceCard;
class FlowDestCard;
class FlowVocalCenterCard;

class FlowStageWidget : public QWidget {
    Q_OBJECT
public:
    explicit FlowStageWidget(bb::Shared* shm, QWidget* parent = nullptr);
    ~FlowStageWidget() override;

    void tick(bool engineLive);
    void setDeviceChoices(const QVector<QPair<QString, QString>>& sources,
                          const QVector<QPair<QString, QString>>& sinks,
                          const QString hwIn[bb::kHwStrips],
                          const QString busOut[bb::kPhysBuses]);
    void setCurrentDevices(const QString hwIn[bb::kHwStrips],
                           const QString busOut[bb::kPhysBuses]);
    void setVocalState(bool running, bool busy);
    void refreshVocalState();
    void syncFromShm();
    void applyThemeStyles();

    QString activeVocalPreset() const;
    QString activeVocalKey() const;
    bool    isVocalRunning() const { return m_vocalRunning; }

signals:
    void stripEqRequested(int strip);
    void stripFxRequested(int strip);
    void stripDeviceChanged(int strip, const QString& nodeName);
    void stripAnalyzeRequested(int strip);
    void busEqRequested(int bus);
    void busDeviceChanged(int bus, const QString& nodeName);
    void openFullVocalDialogRequested();
    void toggleVocalRequested(bool wantOn);
    void vocalBadgeChanged(const QString& preset, const QString& scaleShort, bool running);
    void statusMessage(const QString& text, int ms = 3500);

protected:
    void paintEvent(QPaintEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void selectStrip(int idx);
    void setHoveredStrip(int idx);
    void setHoveredBus(int bus);
    void toggleRouteForSelected(int bus);
    void beginCableDrag(int strip, const QPointF& globalPos);
    void moveCableDrag(const QPointF& globalPos);
    void endCableDrag(const QPointF& globalPos);
    void setPinnedSpecSource(int specSrc);
    void openSpectrumSourceMenu(const QPoint& globalPos);
    void stepPinnedSpecSource(int delta);
    void releaseOwnedSpec();
    int  focusStripIndex() const { return m_hoveredStrip >= 0 ? m_hoveredStrip : m_selectedStrip; }

    bb::Shared* m_shm = nullptr;
    int         m_selectedStrip = 0;
    int         m_hoveredStrip = -1;
    int         m_hoveredBus = -1;
    int         m_dragSrcStrip = -1;
    int         m_dragHoverBus = -1;
    int         m_ownedSpecSrc = bb::kSpecNone;
    int         m_pinnedSpecSrc = bb::kSpecNone;
    QPointF     m_dragCursorPos;
    bool        m_engineLive = true;
    bool        m_vocalRunning = false;
    bool        m_vocalBusy = false;
    double        m_wavePhase = 0.0;
    QElapsedTimer m_frameClock;
    float         m_smoothStripLv[bb::kStrips] = {};
    float         m_peakStripLv[bb::kStrips] = {};
    float         m_smoothBusLv[bb::kBuses] = {};
    float         m_peakBusLv[bb::kBuses] = {};
    float         m_smoothBins[bb::kSpecBins] = {};

    QVector<FlowSourceCard*> m_sources;
    FlowVocalCenterCard*     m_center = nullptr;
    QVector<FlowDestCard*>   m_dests;
    QVector<QLabel*>         m_colHeaders;

    QVector<QPair<QString, QString>> m_srcChoices;
    QVector<QPair<QString, QString>> m_sinkChoices;
    QString m_hwIn[bb::kHwStrips];
    QString m_busOut[bb::kPhysBuses];
};
