// betterbanana GUI - Unified frosted-glass header & Flow Stage host.
#pragma once

#include "../common/protocol.h"

#include <QPair>
#include <QPoint>
#include <QString>
#include <QVector>
#include <QWidget>

class FlowNavPillBar;
class FlowStageWidget;
class ThemePillButton;
class QLabel;
class QPushButton;
class QTimer;

class FluidStudioView : public QWidget {
    Q_OBJECT
public:
    explicit FluidStudioView(bb::Shared* shm, QWidget* parent = nullptr);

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
    void showToast(const QString& text, int ms = 3500);
    void setRecorderButtonChecked(bool on);
    void applyThemeStyles();

    QSize minimumRecommendedSize() const { return QSize(1180, 680); }

signals:
    void stripEqRequested(int strip);
    void stripFxRequested(int strip);
    void stripDeviceChanged(int strip, const QString& nodeName);
    void stripAnalyzeRequested(int strip);
    void busEqRequested(int bus);
    void busDeviceChanged(int bus, const QString& nodeName);
    void toggleVocalRequested(bool wantOn);
    void openFullVocalDialogRequested();
    void openAppsRequested();
    void toggleRecorderRequested(bool on);
    void studioMenuRequested(const QPoint& globalPos);
    void themeMenuRequested(const QPoint& globalPos);
    void themeStepRequested(int delta);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateVocalCtaText(const QString& preset, const QString& shortScale, bool running);
    void repositionToast();

    bb::Shared* m_shm = nullptr;
    bool        m_vocalRunning = false;
    bool        m_vocalBusy = false;

    QPushButton*     m_brandBadge = nullptr;
    QPushButton*     m_brandBtn = nullptr;
    QPushButton*     m_engineBadge = nullptr;
    QPushButton*     m_menuBtn = nullptr;
    FlowNavPillBar*  m_navBar = nullptr;
    ThemePillButton* m_themeBtn = nullptr;
    QPushButton*     m_vocalBtn = nullptr;

    FlowStageWidget* m_flowStage = nullptr;
    QLabel*          m_toastLbl = nullptr;
    QTimer*          m_toastTimer = nullptr;
};
