// betterbanana GUI - main console window.
#pragma once

#include "../common/protocol.h"
#include "buswidget.h"
#include "recorderwidget.h"
#include "stripwidget.h"

#include <QMainWindow>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>
#include <functional>

class AppsDialog;
class AlignDialog;
class DiagnoseDialog;
class FluidStudioView;
class QAction;
class QCloseEvent;
class QComboBox;
class QFileSystemWatcher;
class QFrame;
class QHBoxLayout;
class QLabel;
class QMenu;
class QPushButton;
class QResizeEvent;
class QScrollArea;
class QSplitter;
class QStackedWidget;
class QTimer;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(bb::Shared* shm, QWidget* parent = nullptr);

    void openVbanDialog();
    void openAppsDialog();
    void openBusEq(int bus);
    void openStripEq(int strip);
    void openStripFx(int strip);
    void openDuckDialog();
    void openStreamDialog();
    void openDiagnoseDialog();
    void openAlignDialog();
    // Public because a diagnostic finding offers it as its fix.
    void restartEngine();

private:
    void engineVersionChanged();
    void watchAlignment();

private slots:
    void tick();
    void refreshDevices();
    void applyTheme(int index);
    void refreshAutostart();
    void offerRecoveredMix();
    void undo();
    void redo();

protected:
    void closeEvent(QCloseEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void refreshDevicesAsync(std::function<void()> onDone);
    void finishRestartEngine(bool resumeTimer);
    void writeRouting();
    void applyDeviceEq(int bus, const QString& device);
    void applyDeviceStrip(int strip, const QString& device);
    void snapshotTick();
    void applyState(const QByteArray& text);
    void refreshUndoActions();
    void reportMissingDevices();
    void populateStartupMenu(QMenu* menu);
    void openMicAnalyzer(const QString& source, const QString& label);
    void populateAnalyzerMenu(QMenu* menu);
    void runVocalTool(const QStringList& args, int timeoutMs,
                      std::function<void(bool ok, int code, const QString& err)> done);
    void toggleVocalChain(bool wantOn);
    void openVocalDialog();
    void openVocalRackUi();
    void resetVocalRack();
    void refreshVocalStatus();
    void syncVocalPresetCombo();
    void applyVocalRouting(bool singingOn);
    void updateVocalUi();
    void showVocalMenu(const QPoint& globalPos);
    void readRouting();
    void applyAppRules();
    void applyAppRulesWith(const QString& sinksJson, const QString& sinkInputs,
                           const QString& sinkShort, const QString& sourceOutputs,
                           const QString& sourceShort, bool complete);
    void buildMenus();
    QFrame* buildCommandBar();
    void refreshToolbarState();
    void setStripDspVisible(bool on);
    void setRecorderVisible(bool on);
    void commitAsSettled();
    bool loadPresetFile(const QString& path);
    void rebuildPresetBar();
    void setPresetBarVisible(bool on);
    void setUiMode(bool fluid);
    void showStudioMenu(const QPoint& globalPos);
    void showThemeMenu(const QPoint& globalPos);
    void savePresetAs();
    void presetMenu(QWidget* anchor, const QString& name, const QString& path,
                    const QPoint& pos);
    void refreshTitle();
    void restoreWindowGeometry();
    void saveWindowGeometry();
    void refreshCardStates();
    void say(const QString& text, int ms = 4000);
    void showAbout();

    bb::Shared* m_shm;
    QVector<StripWidget*> m_strips;
    QVector<BusWidget*>   m_buses;
    RecorderWidget*       m_recorder = nullptr;
    QTimer*  m_timer = nullptr;
    QLabel*  m_status = nullptr;
    uint32_t m_lastHeartbeat = 0;
    int      m_stallTicks = 0;
    int      m_syncTicks = 0;
    int      m_stateTicks = 0;
    int      m_travel = 0;
    QScrollArea* m_scroll = nullptr;
    QWidget* m_central = nullptr;
    QSplitter* m_consoleSplit = nullptr;
    QFrame*  m_commandBar = nullptr;
    QWidget* m_recContainer = nullptr;
    QWidget* m_classicPage = nullptr;
    QStackedWidget* m_viewStack = nullptr;
    FluidStudioView* m_fluidView = nullptr;
    QAction* m_fluidModeAct = nullptr;
    bool     m_fluidMode = true;
    int      m_consoleChrome = 0;
    bool     m_layoutDirty = true;
    uint32_t m_devRound = 0;
    uint32_t m_autoRound = 0;

    QVector<QAction*> m_themeActions;
    QAction* m_autoEngine = nullptr;
    QAction* m_autoGui = nullptr;
    QAction* m_restartAct = nullptr;
    QAction* m_presetBarAct = nullptr;
    QAction* m_dspAct = nullptr;
    QAction* m_recAct = nullptr;
    QPushButton* m_toolApps = nullptr;
    QPushButton* m_toolStream = nullptr;
    QPushButton* m_toolDuck = nullptr;
    QPushButton* m_toolAlign = nullptr;
    QPushButton* m_toolCheck = nullptr;
    QPushButton* m_clipBtn = nullptr;
    QPushButton* m_dspToggleBtn = nullptr;
    QPushButton* m_recToggleBtn = nullptr;
    QLabel*      m_enginePill   = nullptr;
    QPushButton* m_vocalBtn = nullptr;
    QComboBox*   m_vocalPreset = nullptr;
    QPushButton* m_vocalGuiBtn = nullptr;
    QAction* m_vocalToggleAct = nullptr;
    QAction* m_vocalAutoRouteAct = nullptr;
    bool m_vocalRunning = false;
    bool m_vocalBusy = false;
    bool m_vocalPollBusy = false;
    int  m_vocalTicks = 0;
    bool m_vocalSwitched = false;
    int  m_vocalMicStrip = 0;
    int  m_vocalCableStrip = 2;
    bool m_vocalSavedMicMuted = false;
    bool m_vocalSavedCableMono = false;
    bool m_vocalChangedCableDev = false;
    QString m_vocalSavedCableDev;
    bool m_vocalSavedCableBus[bb::kBuses] = {};

    QWidget*            m_presetBar   = nullptr;
    QHBoxLayout*        m_presetLay   = nullptr;
    QFileSystemWatcher* m_presetWatch = nullptr;
    QStringList         m_presetOrder;
    AppsDialog*     m_apps = nullptr;
    DiagnoseDialog* m_diag = nullptr;
    AlignDialog*    m_align = nullptr;
    QSet<int>   m_ruledStreams;
    bool        m_ruleBusy = false;
    int         m_ruleWait = 0;
    uint32_t    m_ruleRound = 0;
    int         m_ruleTicks = 0;

    QString  m_presetName;
    bool     m_dirty = false;
    bool     m_engineLive = true;
    bool     m_restarting = false;
    bool     m_versionLost = false;
    float    m_outLatSeen[bb::kPhysBuses] = { -1.0f, -1.0f, -1.0f };
    int      m_alignTicks = 0;
    QLabel*  m_alert = nullptr;
    QString  m_statusColour;
    bool     m_statusLive = false;
    int      m_statusTheme = -1;

    int        m_enginePid = 0;
    QByteArray m_recovered;
    QFrame*    m_offer = nullptr;
    QLabel*    m_offerText = nullptr;

    QVector<QByteArray> m_undo, m_redo;
    QByteArray  m_committed;
    QByteArray  m_seen;
    QByteArray  m_cleanState;
    int         m_undoTicks = 0;
    QAction*    m_undoAct = nullptr;
    QAction*    m_redoAct = nullptr;

    QString  m_hwIn[bb::kHwStrips];
    QString  m_busOut[bb::kPhysBuses];
};
