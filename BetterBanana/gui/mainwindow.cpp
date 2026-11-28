#include "mainwindow.h"
#include "aligndialog.h"
#include "color.h"
#include "diagnosedialog.h"
#include "dialogs.h"
#include "eqdialog.h"
#include "fluidview.h"
#include "fxdialog.h"
#include "metrics.h"
#include "pactl.h"
#include "theme.h"
#include "uihelpers.h"
#include "vocaldialog.h"
#include "../common/preset.h"
#include "../engine/delay.h"

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace bb;

// ---------------------------------------------------------------------------
// MainWindow
// ---------------------------------------------------------------------------
MainWindow::MainWindow(Shared* shm, QWidget* parent)
    : QMainWindow(parent), m_shm(shm)
{
    refreshTitle();

    auto* central = new QWidget;
    auto* outer = new QVBoxLayout(central);
    outer->setContentsMargins(bbui::gapM(), bbui::gapM(), bbui::gapM(), bbui::gapM());
    outer->setSpacing(bbui::gapM());

    m_alert = new QLabel;
    m_alert->setProperty("role", "alert");
    m_alert->setWordWrap(true);
    m_alert->setVisible(false);

    m_offer = new QFrame;
    m_offer->setProperty("role", "offer");
    m_offer->setVisible(false);
    {
        auto* lay = new QHBoxLayout(m_offer);
        lay->setContentsMargins(bbui::px(10), bbui::px(6), bbui::px(6), bbui::px(6));
        lay->setSpacing(bbui::gapM());
        m_offerText = new QLabel;
        m_offerText->setWordWrap(true);
        lay->addWidget(m_offerText, 1);
        auto* put = new QPushButton("Put my mix back");
        put->setProperty("cta", "primary");
        connect(put, &QPushButton::clicked, this, [this] {
            const QByteArray keep = m_recovered;
            m_recovered.clear();
            m_offer->setVisible(false);
            if (keep.isEmpty() || !shm_compatible(m_shm)) return;
            applyState(keep);
            say("Your mix is back", 6000);
        });
        lay->addWidget(put);
        auto* keep = new QPushButton("Keep this one");
        connect(keep, &QPushButton::clicked, this, [this] {
            m_recovered.clear();
            m_offer->setVisible(false);
        });
        lay->addWidget(keep);
    }

    m_presetBar = new QWidget;
    m_presetLay = new QHBoxLayout(m_presetBar);
    m_presetLay->setContentsMargins(0, 0, 0, 0);
    m_presetLay->setSpacing(bbui::gapS());
    outer->addWidget(m_presetBar);

    QDir().mkpath(QString::fromStdString(presets_path()));
    m_presetWatch = new QFileSystemWatcher(this);
    m_presetWatch->addPath(QString::fromStdString(presets_path()));
    connect(m_presetWatch, &QFileSystemWatcher::directoryChanged, this,
            [this] { rebuildPresetBar(); });

    for (int i = 0; i < 9; ++i) {
        auto* sc = new QShortcut(QKeySequence(QString("Ctrl+%1").arg(i + 1)), this);
        connect(sc, &QShortcut::activated, this, [this, i] {
            if (i >= m_presetOrder.size()) return;
            const QString name = m_presetOrder[i];
            if (loadPresetFile(QString::fromStdString(preset_path_for(name.toStdString()))))
                say("Loaded \"" + name + "\"");
        });
    }

    auto makeVSep = []() {
        auto* sep = new QFrame;
        sep->setProperty("role", "vsep");
        return sep;
    };

    m_consoleSplit = new QSplitter(Qt::Horizontal);
    m_consoleSplit->setChildrenCollapsible(false);
    m_consoleSplit->setHandleWidth(bbui::px(6));

    // --- Inputs Section -----------------------------------------------------
    auto* inSec = new QFrame;
    inSec->setProperty("role", "section");
    auto* inSecLay = new QVBoxLayout(inSec);
    inSecLay->setContentsMargins(bbui::gapM(), bbui::gapS(), bbui::gapM(), bbui::gapM());
    inSecLay->setSpacing(bbui::gapS());
    {
        auto* hdr = new QHBoxLayout;
        hdr->addWidget(makeLabel("INPUT CHANNELS", "secTitle", Qt::AlignLeft | Qt::AlignVCenter));
        hdr->addStretch(1);
        hdr->addWidget(makeLabel("Hardware 1\u20133  \u00B7  Virtual VAIO / AUX / VAIO3",
                                 "caption", Qt::AlignRight | Qt::AlignVCenter));
        inSecLay->addLayout(hdr);
    }
    auto* inRow = new QHBoxLayout;
    inRow->setSpacing(bbui::gapXS() + 1);
    for (int i = 0; i < kStrips; ++i) {
        auto* s = new StripWidget(m_shm, i, i < kHwStrips, kStripTitle[i]);
        connect(s, &StripWidget::routingChanged, this,
                [this](int idx, const QString& n) {
                    m_hwIn[idx] = n;
                    writeRouting();
                    applyDeviceStrip(idx, n);
                });
        connect(s, &StripWidget::eqEditRequested, this, &MainWindow::openStripEq);
        connect(s, &StripWidget::fxEditRequested, this, &MainWindow::openStripFx);
        connect(s, &StripWidget::statusMessage, this,
                [this](const QString& t) { say(t, 7000); });
        m_strips.push_back(s);
        inRow->addWidget(s);
        if (i == kHwStrips - 1) {
            inRow->addSpacing(bbui::gapS());
            inRow->addWidget(makeVSep());
            inRow->addSpacing(bbui::gapS());
        }
    }
    inSecLay->addLayout(inRow);
    m_consoleSplit->addWidget(inSec);

    // --- Buses Section ------------------------------------------------------
    auto* outSec = new QFrame;
    outSec->setProperty("role", "section");
    auto* outSecLay = new QVBoxLayout(outSec);
    outSecLay->setContentsMargins(bbui::gapM(), bbui::gapS(), bbui::gapM(), bbui::gapM());
    outSecLay->setSpacing(bbui::gapS());
    {
        auto* hdr = new QHBoxLayout;
        hdr->addWidget(makeLabel("OUTPUT BUSES", "secTitle", Qt::AlignLeft | Qt::AlignVCenter));
        hdr->addStretch(1);
        hdr->addWidget(makeLabel("Physical (A1\u2013A3)  \u00B7  Virtual (B1\u2013B2)",
                                 "caption", Qt::AlignRight | Qt::AlignVCenter));
        outSecLay->addLayout(hdr);
    }
    auto* outRow = new QHBoxLayout;
    outRow->setSpacing(bbui::gapXS() + 1);
    for (int b = 0; b < kBuses; ++b) {
        auto* w = new BusWidget(m_shm, b, b < kPhysBuses, kBusLabel[b]);
        connect(w, &BusWidget::routingChanged, this,
                [this](int idx, const QString& n) {
                    m_busOut[idx] = n;
                    writeRouting();
                    applyDeviceEq(idx, n);
                });
        connect(w, &BusWidget::eqEditRequested, this, &MainWindow::openBusEq);
        connect(w, &BusWidget::statusMessage, this,
                [this](const QString& t) { say(t, 7000); });
        m_buses.push_back(w);
        outRow->addWidget(w);
        if (b == kPhysBuses - 1) {
            outRow->addSpacing(bbui::gapS());
            outRow->addWidget(makeVSep());
            outRow->addSpacing(bbui::gapS());
        }
    }
    outSecLay->addLayout(outRow);
    m_consoleSplit->addWidget(outSec);

    m_consoleSplit->setStretchFactor(0, 6);
    m_consoleSplit->setStretchFactor(1, 5);
    {
        const QByteArray splitState = QSettings("betterbanana", "gui").value("consoleSplit").toByteArray();
        if (!splitState.isEmpty()) m_consoleSplit->restoreState(splitState);
    }

    outer->addWidget(m_consoleSplit, 0);
    outer->addStretch(1);

    auto* scroll = new QScrollArea;
    m_scroll = scroll;
    m_central = central;
    scroll->setWidget(central);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    m_recorder = new RecorderWidget(m_shm);
    m_recContainer = new QWidget;
    {
        auto* r = new QHBoxLayout(m_recContainer);
        r->setContentsMargins(bbui::gapM(), 0, bbui::gapM(), bbui::gapM());
        r->addWidget(m_recorder);
    }

    m_commandBar = buildCommandBar();

    m_classicPage = new QWidget;
    {
        auto* cl = new QVBoxLayout(m_classicPage);
        cl->setContentsMargins(0, 0, 0, 0);
        cl->setSpacing(0);
        cl->addWidget(m_commandBar);
        cl->addWidget(scroll, 1);
    }

    m_fluidView = new FluidStudioView(m_shm, this);
    connect(m_fluidView, &FluidStudioView::stripEqRequested, this, &MainWindow::openStripEq);
    connect(m_fluidView, &FluidStudioView::stripFxRequested, this, &MainWindow::openStripFx);
    connect(m_fluidView, &FluidStudioView::busEqRequested,   this, &MainWindow::openBusEq);
    connect(m_fluidView, &FluidStudioView::openAppsRequested, this, &MainWindow::openAppsDialog);
    connect(m_fluidView, &FluidStudioView::toggleRecorderRequested, this, &MainWindow::setRecorderVisible);
    connect(m_fluidView, &FluidStudioView::stripDeviceChanged, this,
            [this](int idx, const QString& n) {
                if (idx < 0 || idx >= kHwStrips) return;
                m_hwIn[idx] = n;
                writeRouting();
                if (idx < m_strips.size()) m_strips[idx]->setDeviceValue(n);
                applyDeviceStrip(idx, n);
                refreshCardStates();
            });
    connect(m_fluidView, &FluidStudioView::busDeviceChanged, this,
            [this](int b, const QString& n) {
                if (b < 0 || b >= kPhysBuses) return;
                m_busOut[b] = n;
                writeRouting();
                if (b < m_buses.size()) m_buses[b]->setDeviceValue(n);
                applyDeviceEq(b, n);
                refreshCardStates();
            });
    connect(m_fluidView, &FluidStudioView::stripAnalyzeRequested, this, [this](int idx) {
        if (idx < 0 || idx >= kHwStrips || m_hwIn[idx].isEmpty()) return;
        const QString lbl = labelFor(m_shm, true, idx, QString("Input %1").arg(idx + 1));
        openMicAnalyzer(m_hwIn[idx], lbl);
    });
    connect(m_fluidView, &FluidStudioView::toggleVocalRequested, this, &MainWindow::toggleVocalChain);
    connect(m_fluidView, &FluidStudioView::openFullVocalDialogRequested, this, &MainWindow::openVocalDialog);
    connect(m_fluidView, &FluidStudioView::studioMenuRequested, this, &MainWindow::showStudioMenu);
    connect(m_fluidView, &FluidStudioView::themeMenuRequested, this, &MainWindow::showThemeMenu);
    connect(m_fluidView, &FluidStudioView::themeStepRequested, this, [this](int delta) {
        const auto& all = builtinThemes();
        if (all.isEmpty()) return;
        const int n = all.size();
        const int next = ((themeIndex() + delta) % n + n) % n;
        applyTheme(next);
        say(QString("Theme \u2192 %1").arg(theme().name), 2200);
    });

    m_viewStack = new QStackedWidget;
    m_viewStack->addWidget(m_fluidView);
    m_viewStack->addWidget(m_classicPage);

    auto* frame = new QWidget;
    auto* fl = new QVBoxLayout(frame);
    fl->setContentsMargins(0, 0, 0, 0);
    fl->setSpacing(0);
    fl->addWidget(m_alert);
    fl->addWidget(m_offer);
    fl->addWidget(m_viewStack, 1);
    fl->addWidget(m_recContainer);
    setCentralWidget(frame);

    buildMenus();

    m_status = new QLabel;
    statusBar()->addPermanentWidget(m_status);

    QSettings st("betterbanana", "gui");
    applyTheme(st.value("theme", 0).toInt());
    setStripDspVisible(st.value("view/showStripDsp", true).toBool());
    setRecorderVisible(st.value("view/showRecorder", true).toBool());
    const bool startFluid = st.value("view/uiMode", "fluid").toString() != QLatin1String("classic");
    setUiMode(startFluid);
    restoreWindowGeometry();

    m_travel = bbui::travel();
    for (auto* s : m_strips) { s->setTravel(m_travel); s->pullFromShm(); }
    for (auto* b : m_buses)  { b->setTravel(m_travel); b->pullFromShm(); }
    readRouting();
    refreshDevices();
    refreshToolbarState();

    m_cleanState = m_committed = m_seen = QByteArray::fromStdString(preset_serialize(m_shm));
    refreshUndoActions();

    rebuildPresetBar();
    setPresetBarVisible(QSettings("betterbanana", "gui").value("presetBar", true).toBool());
    syncVocalPresetCombo();
    updateVocalUi();
    refreshVocalStatus();

    m_layoutDirty = true;
    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &MainWindow::tick);
    m_timer->start(16);
}

void MainWindow::refreshTitle()
{
    QString t = "BetterBanana";
    if (!m_presetName.isEmpty()) t += "  -  " + m_presetName;
    if (m_dirty) t += " *";
    if (windowTitle() != t) setWindowTitle(t);
}

void MainWindow::say(const QString& text, int ms)
{
    statusBar()->showMessage(text, ms);
    if (m_fluidMode && m_fluidView) m_fluidView->showToast(text, ms);
}

static QIcon themeSwatch(const Theme& t)
{
    QPixmap pm(bbui::px(44), bbui::px(12));
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r(0.5, 0.5, pm.width() - 1.0, pm.height() - 1.0);
    p.setPen(Qt::NoPen);
    p.setBrush(t.bg);
    p.drawRoundedRect(r, 2, 2);
    const QColor bars[] = { t.panel, t.accent, t.busA, t.busB, t.mute, t.solo };
    const double bw = r.width() / 8.0;
    for (int i = 0; i < 6; ++i) {
        p.setBrush(bars[i]);
        p.drawRect(QRectF(r.left() + bw * (i + 1), r.top() + 2, bw - 1, r.height() - 4));
    }
    p.setPen(QPen(t.border, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r, 2, 2);
    return QIcon(pm);
}

void MainWindow::restoreWindowGeometry()
{
    const QByteArray g = QSettings("betterbanana", "gui").value("geometry/main").toByteArray();
    if (!g.isEmpty() && restoreGeometry(g)) {
        const QRect avail = screen() ? screen()->availableGeometry() : QRect(0, 0, 1280, 720);
        const QSize fit = size().boundedTo(avail.size() - (frameGeometry().size() - size()));
        if (fit != size()) resize(fit);
        if (!avail.intersects(frameGeometry())) move(avail.topLeft());
        return;
    }
    const QRect avail = screen() ? screen()->availableGeometry() : QRect(0, 0, 1280, 720);
    resize(qMin(1500, avail.width() - 40), qMin(860, avail.height() - 60));
}

void MainWindow::saveWindowGeometry()
{
    QSettings st("betterbanana", "gui");
    st.setValue("geometry/main", saveGeometry());
    if (m_consoleSplit) st.setValue("consoleSplit", m_consoleSplit->saveState());
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    saveWindowGeometry();
    QMainWindow::closeEvent(e);
}

void MainWindow::resizeEvent(QResizeEvent* e)
{
    m_layoutDirty = true;
    QMainWindow::resizeEvent(e);
}

void MainWindow::refreshCardStates()
{
    bool anySolo = false;
    for (int i = 0; i < kStrips; ++i)
        anySolo = anySolo || m_shm->strip[i].solo.load(std::memory_order_relaxed) != 0;

    for (int i = 0; i < kStrips && i < m_strips.size(); ++i) {
        auto* w = m_strips[i];
        w->setLive(m_engineLive);
        w->setDimmed(anySolo && m_shm->strip[i].solo.load(std::memory_order_relaxed) == 0);
        const bool named = w->isHardware() && !m_hwIn[qMin(i, kHwStrips - 1)].isEmpty();
        w->setAttached(!named || m_shm->strip[i].present.load(std::memory_order_relaxed) != 0);
    }
    for (auto* b : m_buses) b->setLive(m_engineLive);

    QStringList busNames;
    for (int b = 0; b < kBuses; ++b) busNames << labelFor(m_shm, false, b, kBusLabel[b]);
    for (auto* w : m_strips) w->refreshBusTips(busNames);
}

void MainWindow::showAbout()
{
    QMessageBox box(this);
    box.setWindowTitle("About BetterBanana");
    box.setTextFormat(Qt::RichText);
    box.setText(QString("<b>BetterBanana %1</b><br>A Voicemeeter-Banana-style "
                        "mixer for PipeWire.")
                    .arg(QApplication::applicationVersion()));
    box.setInformativeText(
        QString("Engine protocol v%1  ·  %2 Hz  ·  %3 inputs, %4 buses<br><br>"
                "MIT licensed. <a href=\"https://github.com/Zykoraa/Linux-Apps\">"
                "github.com/Zykoraa/Linux-Apps</a>")
            .arg(kVersion).arg(m_shm->samplerate.load()).arg(kStrips).arg(kBuses));
    box.exec();
}

void MainWindow::openVbanDialog() { VbanDialog(m_shm, this).exec(); }

void MainWindow::openBusEq(int bus)
{
    if (bus < 0 || bus >= kBuses) return;
    EqEditorDialog(m_shm, &m_shm->bus[bus].eq, spec_bus_src(bus),
                   labelFor(m_shm, false, bus, kBusLabel[bus]), bus, this).exec();
    m_buses[bus]->pullFromShm();
}

void MainWindow::openStripEq(int strip)
{
    if (strip < 0 || strip >= kStrips) return;
    EqEditorDialog(m_shm, &m_shm->strip[strip].eq, spec_strip_src(strip),
                   labelFor(m_shm, true, strip, kStripTitle[strip]), -1, this).exec();
    m_strips[strip]->pullFromShm();
}

void MainWindow::openStripFx(int strip)
{
    if (strip < 0 || strip >= kStrips) return;
    VoiceFxDialog(m_shm, strip, labelFor(m_shm, true, strip, kStripTitle[strip]), this).exec();
    m_strips[strip]->pullFromShm();
}

void MainWindow::openDuckDialog()   { DuckDialog(m_shm, this).exec(); }
void MainWindow::openStreamDialog() { StreamDialog(m_shm, this).exec(); }

void MainWindow::openAppsDialog()
{
    if (!m_apps) m_apps = new AppsDialog(this);
    m_apps->show();
    m_apps->raise();
    m_apps->activateWindow();
}

void MainWindow::openAlignDialog()
{
    if (!m_align) m_align = new AlignDialog(m_shm, this);
    m_align->show();
    m_align->raise();
    m_align->activateWindow();
}

void MainWindow::openDiagnoseDialog()
{
    if (!m_diag) m_diag = new DiagnoseDialog(m_shm, [this] { restartEngine(); }, this);
    else         m_diag->recheck();
    m_diag->show();
    m_diag->raise();
    m_diag->activateWindow();
}

// --- external helpers (mic-gain, bb-vocal-chain) ----------------------------
static QString findMicGain()
{
    const QStringList known = {
        QDir::homePath() + "/.local/bin/mic-gain",
        "/usr/local/bin/mic-gain",
        "/usr/bin/mic-gain",
    };
    for (const QString& p : known)
        if (QFileInfo(p).isExecutable()) return p;
    return QStandardPaths::findExecutable("mic-gain");
}

static QString findVocalTool()
{
    const QStringList known = {
        QCoreApplication::applicationDirPath() + "/bb-vocal-chain",
        QDir::homePath() + "/.local/bin/bb-vocal-chain",
        "/usr/local/bin/bb-vocal-chain",
        "/usr/bin/bb-vocal-chain",
    };
    for (const QString& p : known)
        if (QFileInfo(p).isExecutable()) return p;
    return QStandardPaths::findExecutable("bb-vocal-chain");
}

void MainWindow::runVocalTool(const QStringList& args, int timeoutMs,
                              std::function<void(bool ok, int code, const QString& err)> done)
{
    const QString tool = findVocalTool();
    if (tool.isEmpty()) {
        if (done) done(false, -1, QStringLiteral("bb-vocal-chain was not found."));
        return;
    }
    runProcAsync(tool, args, this,
                 [cb = std::move(done)](int code, const QString&, const QString& stderrText) {
        if (!cb) return;
        cb(code == 0, code, stderrText.trimmed());
    }, timeoutMs);
}

void MainWindow::updateVocalUi()
{
    if (m_vocalBtn) {
        QSignalBlocker b(m_vocalBtn);
        m_vocalBtn->setChecked(m_vocalRunning);
        m_vocalBtn->setEnabled(!m_vocalBusy);
        m_vocalBtn->setText(m_vocalRunning ? "Vocal Chain: ON" : "Vocal Chain");
    }
    if (m_vocalPreset) m_vocalPreset->setEnabled(!m_vocalBusy);
    if (m_vocalGuiBtn) m_vocalGuiBtn->setEnabled(!m_vocalBusy);
    if (m_vocalToggleAct) {
        QSignalBlocker b(m_vocalToggleAct);
        m_vocalToggleAct->setChecked(m_vocalRunning);
        m_vocalToggleAct->setEnabled(!m_vocalBusy);
        m_vocalToggleAct->setText(m_vocalRunning ? "&Stop vocal chain" : "&Start vocal chain");
    }
    if (m_fluidView) m_fluidView->setVocalState(m_vocalRunning, m_vocalBusy);
}

void MainWindow::syncVocalPresetCombo()
{
    if (!m_vocalPreset) return;
    VocalDialog::readPresetsAndStateAsync(this, [this](const QStringList& names, const QString& active) {
        if (!m_vocalPreset) return;
        QSignalBlocker b(m_vocalPreset);
        m_vocalPreset->clear();
        for (const QString& pn : names) m_vocalPreset->addItem(pn, pn);
        m_vocalPreset->insertSeparator(m_vocalPreset->count());
        m_vocalPreset->addItem("(Custom)", QStringLiteral("Custom"));
        int idx = m_vocalPreset->findData(active);
        if (idx < 0) idx = m_vocalPreset->findData("Custom");
        if (idx >= 0) m_vocalPreset->setCurrentIndex(idx);
    });
}

void MainWindow::openVocalDialog()
{
    VocalDialog dlg(this);
    connect(&dlg, &VocalDialog::presetChanged, this, [this](const QString&) {
        syncVocalPresetCombo();
    });
    connect(&dlg, &VocalDialog::presetsUpdated, this, [this]() {
        syncVocalPresetCombo();
    });
    connect(&dlg, &VocalDialog::openAdvancedRackRequested, this, &MainWindow::openVocalRackUi);
    dlg.exec();
    syncVocalPresetCombo();
    if (m_fluidView) m_fluidView->refreshVocalState();
}

void MainWindow::applyVocalRouting(bool singingOn)
{
    if (!m_vocalAutoRouteAct || !m_vocalAutoRouteAct->isChecked()) return;
    if (!m_shm || !shm_compatible(m_shm)) return;

    const QString cableId = QString("%1%2").arg(kCablePrefix).arg(1);

    if (singingOn) {
        if (m_vocalSwitched) return;
        int micStrip = 0;
        for (int i = 0; i < kHwStrips; ++i) {
            if (!m_hwIn[i].isEmpty() && !m_hwIn[i].startsWith(kCablePrefix)) {
                micStrip = i;
                break;
            }
        }
        int cableStrip = 2;
        for (int i = 0; i < kHwStrips; ++i) {
            if (m_hwIn[i] == cableId) { cableStrip = i; break; }
        }
        m_vocalSavedCableDev = m_hwIn[cableStrip];
        m_vocalChangedCableDev = (m_hwIn[cableStrip] != cableId);
        if (m_vocalChangedCableDev) {
            m_hwIn[cableStrip] = cableId;
            writeRouting();
            if (cableStrip < m_strips.size()) m_strips[cableStrip]->setDeviceValue(cableId);
        }

        StripParams& micP = m_shm->strip[micStrip];
        StripParams& cabP = m_shm->strip[cableStrip];
        m_vocalMicStrip = micStrip;
        m_vocalCableStrip = cableStrip;
        m_vocalSavedMicMuted = micP.mute.load() != 0;
        m_vocalSavedCableMono = cabP.mono.load() != 0;
        bool anyBus = false;
        for (int b = 0; b < kBuses; ++b) {
            m_vocalSavedCableBus[b] = cabP.bus_on[b].load() != 0;
            const bool micBus = micP.bus_on[b].load() != 0;
            cabP.bus_on[b].store(micBus ? 1 : 0);
            if (micBus) anyBus = true;
        }
        if (!anyBus) {
            cabP.bus_on[0].store(1);
            cabP.bus_on[kPhysBuses].store(1);
            cabP.bus_on[kPhysBuses + 1].store(1);
        }
        cabP.mono.store(0);
        cabP.mute.store(0);
        micP.mute.store(1);
        m_vocalSwitched = true;
        if (micStrip < m_strips.size()) m_strips[micStrip]->pullFromShm();
        if (cableStrip < m_strips.size()) m_strips[cableStrip]->pullFromShm();
        return;
    }

    if (!m_vocalSwitched) return;
    if (m_vocalCableStrip >= 0 && m_vocalCableStrip < kHwStrips) {
        if (m_vocalChangedCableDev) {
            m_hwIn[m_vocalCableStrip] = m_vocalSavedCableDev;
            writeRouting();
            if (m_vocalCableStrip < m_strips.size())
                m_strips[m_vocalCableStrip]->setDeviceValue(m_vocalSavedCableDev);
            m_vocalChangedCableDev = false;
        }
        StripParams& cabP = m_shm->strip[m_vocalCableStrip];
        cabP.mono.store(m_vocalSavedCableMono ? 1 : 0);
        for (int b = 0; b < kBuses; ++b)
            cabP.bus_on[b].store(m_vocalSavedCableBus[b] ? 1 : 0);
        if (m_vocalCableStrip < m_strips.size()) m_strips[m_vocalCableStrip]->pullFromShm();
    }
    if (m_vocalMicStrip >= 0 && m_vocalMicStrip < kHwStrips) {
        m_shm->strip[m_vocalMicStrip].mute.store(m_vocalSavedMicMuted ? 1 : 0);
        if (m_vocalMicStrip < m_strips.size()) m_strips[m_vocalMicStrip]->pullFromShm();
    }
    m_vocalSwitched = false;
}

void MainWindow::toggleVocalChain(bool wantOn)
{
    if (m_vocalBusy) { updateVocalUi(); return; }
    if (findVocalTool().isEmpty()) {
        QMessageBox::warning(this, "BetterBanana",
            "bb-vocal-chain was not found.\n\n"
            "Re-run BetterBanana's install script so bb-vocal-chain is installed.");
        updateVocalUi();
        return;
    }

    QStringList args;
    if (wantOn) {
        QString mic;
        for (int i = 0; i < kHwStrips; ++i) {
            if (!m_hwIn[i].isEmpty() && !m_hwIn[i].startsWith(kCablePrefix)) {
                mic = m_hwIn[i];
                break;
            }
        }
        args << "start";
        if (!mic.isEmpty()) args << "--mic" << mic;
        args << "--cable" << "bb_cable2";
    } else {
        args << "stop";
    }

    m_vocalBusy = true;
    updateVocalUi();
    say(wantOn ? "Starting vocal chain..." : "Stopping vocal chain...");

    runVocalTool(args, 15000, [this, wantOn](bool ok, int code, const QString& err) {
        m_vocalBusy = false;
        if (ok) {
            m_vocalRunning = wantOn;
            applyVocalRouting(wantOn);
            updateVocalUi();
            say(wantOn ? "Vocal chain running on Cable 2 (HW IN 3)"
                       : "Vocal chain stopped", 5000);
        } else {
            updateVocalUi();
            refreshVocalStatus();
            const QString msg = err.isEmpty() ? QString("exit %1").arg(code) : err;
            say("Vocal chain failed: " + msg, 7000);
            QMessageBox::warning(this, "BetterBanana",
                "Could not " + QString(wantOn ? "start" : "stop") + " the vocal chain:\n\n" + msg);
        }
    });
}

void MainWindow::openVocalRackUi()
{
    if (m_vocalBusy) return;
    if (findVocalTool().isEmpty()) {
        QMessageBox::warning(this, "BetterBanana", "bb-vocal-chain was not found.");
        return;
    }

    QString mic;
    for (int i = 0; i < kHwStrips; ++i) {
        if (!m_hwIn[i].isEmpty() && !m_hwIn[i].startsWith(kCablePrefix)) {
            mic = m_hwIn[i];
            break;
        }
    }
    QStringList args{ "gui" };
    if (!mic.isEmpty()) args << "--mic" << mic;
    args << "--cable" << "bb_cable2";

    m_vocalBusy = true;
    updateVocalUi();
    say("Opening Carla vocal rack...");

    runVocalTool(args, 15000, [this](bool ok, int code, const QString& err) {
        m_vocalBusy = false;
        if (ok) {
            m_vocalRunning = true;
            if (!m_vocalSwitched) applyVocalRouting(true);
            updateVocalUi();
            say("Opened Carla vocal rack UI", 5000);
        } else {
            updateVocalUi();
            refreshVocalStatus();
            const QString msg = err.isEmpty() ? QString("exit %1").arg(code) : err;
            say("Could not open Carla rack: " + msg, 7000);
        }
    });
}

void MainWindow::resetVocalRack()
{
    if (m_vocalBusy) return;
    if (QMessageBox::question(this, "BetterBanana",
            "Reset your Carla vocal chain settings back to the built-in studio preset?")
        != QMessageBox::Yes) return;
    if (findVocalTool().isEmpty()) {
        QMessageBox::warning(this, "BetterBanana", "bb-vocal-chain was not found.");
        return;
    }
    m_vocalBusy = true;
    updateVocalUi();
    runVocalTool({ "reset" }, 10000, [this](bool ok, int code, const QString& err) {
        m_vocalBusy = false;
        updateVocalUi();
        refreshVocalStatus();
        syncVocalPresetCombo();
        if (ok)
            say("Vocal rack reset to defaults", 5000);
        else
            QMessageBox::warning(this, "BetterBanana",
                "Could not reset vocal rack:\n\n" + (err.isEmpty() ? QString::number(code) : err));
    });
}

void MainWindow::refreshVocalStatus()
{
    if (m_vocalBusy || m_vocalPollBusy) return;
    if (findVocalTool().isEmpty()) return;
    m_vocalPollBusy = true;
    runVocalTool({ "status", "--quiet" }, 4000, [this](bool ok, int, const QString&) {
        m_vocalPollBusy = false;
        if (!ok && m_vocalSwitched) applyVocalRouting(false);
        if (ok != m_vocalRunning || !m_vocalBtn) {
            m_vocalRunning = ok;
            updateVocalUi();
        }
    });
}

void MainWindow::showVocalMenu(const QPoint& globalPos)
{
    QMenu m;
    m.addAction(m_vocalRunning ? "Stop vocal chain" : "Start vocal chain", this, [this] {
        toggleVocalChain(!m_vocalRunning);
    });
    m.addAction("Tune & presets...", this, &MainWindow::openVocalDialog);
    m.addAction("Open Carla rack UI (advanced)...", this, &MainWindow::openVocalRackUi);
    m.addSeparator();
    if (m_vocalAutoRouteAct) m.addAction(m_vocalAutoRouteAct);
    m.addAction("Reset rack to defaults...", this, &MainWindow::resetVocalRack);
    m.exec(globalPos);
}

static bool launchInTerminal(const QStringList& cmd, QString* err)
{
    QVector<QPair<QString, QStringList>> terms;
    const QString pref = qEnvironmentVariable("TERMINAL");
    if (!pref.isEmpty()) terms.push_back({ pref, { "-e" } });
    terms.append({
        { "kitty",          { "-e" } },
        { "foot",           { "-e" } },
        { "alacritty",      { "-e" } },
        { "ghostty",        { "-e" } },
        { "wezterm",        { "start", "--" } },
        { "konsole",        { "-e" } },
        { "gnome-terminal", { "--" } },
        { "xfce4-terminal", { "-x" } },
        { "xterm",          { "-e" } },
    });
    for (const auto& t : terms) {
        const QString exe = QStandardPaths::findExecutable(t.first);
        if (exe.isEmpty()) continue;
        if (QProcess::startDetached(exe, t.second + cmd)) return true;
    }
    if (err) *err = "No terminal emulator found (tried kitty, foot, alacritty, "
                    "ghostty, wezterm, konsole, gnome-terminal, xterm).";
    return false;
}

void MainWindow::openMicAnalyzer(const QString& source, const QString& label)
{
    const QString tool = findMicGain();
    if (tool.isEmpty()) {
        QMessageBox::information(this, "BetterBanana",
            "mic-gain is not installed.\n\n"
            "It is a separate tool in the same repository - it measures a "
            "microphone and names the control to change. Install it with:\n\n"
            "    mic-gain/install.sh");
        return;
    }
    const QStringList cmd{ tool, "-s", source };
    QString err;
    if (!launchInTerminal(cmd, &err)) {
        QMessageBox::warning(this, "BetterBanana",
            err + "\n\nRun it yourself with:\n\n    " + cmd.join(" "));
        return;
    }
    say("Analysing " + label + " in a terminal");
}

void MainWindow::populateAnalyzerMenu(QMenu* menu)
{
    menu->clear();
    for (int i = 0; i < kHwStrips; ++i) {
        const QString dev = m_hwIn[i];
        const QString name = labelFor(m_shm, true, i,
                                      QString("HARDWARE INPUT %1").arg(i + 1));
        if (dev.isEmpty() || dev.startsWith(kCablePrefix)) {
            QAction* a = menu->addAction(
                name + (dev.isEmpty() ? "   (no device)" : "   (virtual cable)"));
            a->setEnabled(false);
            continue;
        }
        menu->addAction(name, this, [this, dev, name] { openMicAnalyzer(dev, name); });
    }
    menu->addSeparator();
    for (int b = kPhysBuses; b < kBuses; ++b) {
        const QString node = QString("bb_b%1").arg(b - kPhysBuses + 1);
        const QString name = labelFor(m_shm, false, b, kBusLabel[b]);
        menu->addAction(QString("%1   (%2 - what apps receive)").arg(name, node),
                        this, [this, node, name] { openMicAnalyzer(node, name); });
    }
}

void MainWindow::buildMenus()
{
    auto* file = menuBar()->addMenu("&Preset");
    file->addAction("&Save preset...", QKeySequence("Ctrl+S"), this,
                    &MainWindow::savePresetAs);
    file->addAction("&Load preset...", QKeySequence("Ctrl+O"), this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Load preset",
                              QString::fromStdString(presets_path()), "Presets (*.bbp)");
        if (f.isEmpty()) return;
        if (loadPresetFile(f)) say("Loaded " + f);
    });
    file->addSeparator();
    auto* startup = file->addMenu("Load on &startup");
    startup->setToolTip("Which saved preset the audio engine restores when it starts");
    connect(startup, &QMenu::aboutToShow, this,
            [this, startup] { populateStartupMenu(startup); });
    populateStartupMenu(startup);

    auto* edit = menuBar()->addMenu("&Edit");
    m_undoAct = edit->addAction("&Undo", QKeySequence::Undo, this, &MainWindow::undo);
    m_redoAct = edit->addAction("&Redo", QKeySequence::Redo, this, &MainWindow::redo);
    m_undoAct->setToolTip("Step back through changes to the mixer, however they were made");
    refreshUndoActions();

    auto* eng = menuBar()->addMenu("&Engine");
    eng->addAction("&Applications...", QKeySequence("Ctrl+Shift+A"), this, &MainWindow::openAppsDialog);
    eng->addSeparator();
    eng->addAction("&Refresh device list", QKeySequence("F5"), this, &MainWindow::refreshDevices);
    eng->addAction("Clear c&lip indicators", this, [this] {
        send_cmd(m_shm, kCmdClearClip);
    });
    eng->addAction("Reset &meters", this, [this] {
        send_cmd(m_shm, kCmdResetMeters);
    });
    eng->addSeparator();
    auto* inEq = eng->addMenu("&Input EQ");
    connect(inEq, &QMenu::aboutToShow, this, [this, inEq] {
        inEq->clear();
        for (int i = 0; i < kStrips; ++i)
            inEq->addAction(labelFor(m_shm, true, i, kStripTitle[i]) + "...",
                            this, [this, i] { openStripEq(i); });
    });
    for (int i = 0; i < kStrips; ++i)
        inEq->addAction(labelFor(m_shm, true, i, kStripTitle[i]) + "...",
                        this, [this, i] { openStripEq(i); });

    auto* fxMenu = eng->addMenu("&Voice changer");
    connect(fxMenu, &QMenu::aboutToShow, this, [this, fxMenu] {
        fxMenu->clear();
        for (int i = 0; i < kStrips; ++i)
            fxMenu->addAction(labelFor(m_shm, true, i, kStripTitle[i]) + "...",
                              this, [this, i] { openStripFx(i); });
    });
    for (int i = 0; i < kStrips; ++i)
        fxMenu->addAction(labelFor(m_shm, true, i, kStripTitle[i]) + "...",
                          this, [this, i] { openStripFx(i); });

    auto* vocalMenu = eng->addMenu("Vocal &chain");
    m_vocalToggleAct = vocalMenu->addAction("&Start vocal chain", this,
                                            [this](bool on) { toggleVocalChain(on); });
    m_vocalToggleAct->setCheckable(true);
    vocalMenu->addAction("&Tune && presets...", this, &MainWindow::openVocalDialog);
    vocalMenu->addAction("&Open Carla rack UI (advanced)...", this, &MainWindow::openVocalRackUi);
    vocalMenu->addSeparator();
    m_vocalAutoRouteAct = vocalMenu->addAction(
        "&Auto-switch mic routing (HW 1 \u2194 HW 3)", this, [](bool on) {
            QSettings("betterbanana", "gui").setValue("vocal/autoRoute", on);
        });
    m_vocalAutoRouteAct->setCheckable(true);
    m_vocalAutoRouteAct->setChecked(
        QSettings("betterbanana", "gui").value("vocal/autoRoute", true).toBool());
    vocalMenu->addAction("&Reset rack to defaults...", this, &MainWindow::resetVocalRack);

    auto* eqMenu = eng->addMenu("&Bus EQ");
    connect(eqMenu, &QMenu::aboutToShow, this, [this, eqMenu] {
        eqMenu->clear();
        for (int b = 0; b < kBuses; ++b)
            eqMenu->addAction(labelFor(m_shm, false, b, kBusLabel[b]) + "...",
                              this, [this, b] { openBusEq(b); });
    });
    for (int b = 0; b < kBuses; ++b)
        eqMenu->addAction(labelFor(m_shm, false, b, kBusLabel[b]) + "...",
                          this, [this, b] { openBusEq(b); });
    eng->addAction("&Time alignment...", QKeySequence("Ctrl+T"), this, &MainWindow::openAlignDialog)
       ->setToolTip("Line up outputs that do not arrive at the same moment");
    eng->addAction("Reset &loudness measurement", this, [this] {
        send_cmd(m_shm, kCmdResetLoudness);
        say("Integrated loudness measurement restarted");
    });
    eng->addAction("Sidechain &ducking...", QKeySequence("Ctrl+D"), this, &MainWindow::openDuckDialog);
    eng->addAction("&VBAN streams...", QKeySequence("Ctrl+B"), this, &MainWindow::openVbanDialog);
    eng->addAction("Discord &stream...", this, &MainWindow::openStreamDialog);

    auto* mic = eng->addMenu("Analy&se microphone");
    mic->setToolTip("Measure a microphone and be told which control to change");
    connect(mic, &QMenu::aboutToShow, this, [this, mic] { populateAnalyzerMenu(mic); });
    populateAnalyzerMenu(mic);
    eng->addSeparator();

    eng->addAction("&Check this setup...", this, &MainWindow::openDiagnoseDialog)
       ->setToolTip("Look for the mistakes that do not look like mistakes");
    m_restartAct = eng->addAction("&Restart audio engine...", this,
                                  &MainWindow::restartEngine);
    m_restartAct->setToolTip("Stop and start the mixing process. The first thing to "
                             "try when the audio graph gets stuck");
    connect(eng, &QMenu::aboutToShow, this, [this] {
        m_restartAct->setText(m_engineLive ? "&Restart audio engine..."
                                           : "&Start audio engine...");
    });
    eng->addSeparator();

    auto* boot = eng->addMenu("Start at &login");
    m_autoEngine = boot->addAction("Audio engine", this, [this](bool on) {
        m_autoEngine->setEnabled(false);
        runProcAsync("systemctl", { "--user", on ? "enable" : "disable", kEngineUnit }, this,
                     [this, on](int code, const QString&, const QString&) {
            refreshAutostart();
            if (code == 0)
                say(on ? "Engine will start at login"
                       : "Engine will no longer start at login");
            else
                say("Could not change engine autostart", 5000);
        });
    });
    m_autoEngine->setCheckable(true);
    m_autoGui = boot->addAction("Mixer window", this, [this](bool on) {
        setGuiAutostart(on);
        refreshAutostart();
        say(on ? "Mixer will open at login"
               : "Mixer will no longer open at login");
    });
    m_autoGui->setCheckable(true);
    connect(boot, &QMenu::aboutToShow, this, &MainWindow::refreshAutostart);
    refreshAutostart();

    eng->addSeparator();
    eng->addAction("&Quit GUI", QKeySequence("Ctrl+Q"), this, [this] { close(); });

    auto* view = menuBar()->addMenu("&View");
    m_fluidModeAct = view->addAction("&Fluid Studio Mode", QKeySequence("Ctrl+Shift+F"), this,
                                     [this](bool on) { setUiMode(on); });
    m_fluidModeAct->setCheckable(true);
    m_fluidModeAct->setChecked(true);
    m_fluidModeAct->setToolTip("Switch between modern Fluid Liquid-Tile Studio and Classic Console");
    addAction(m_fluidModeAct);
    view->addSeparator();
    m_presetBarAct = view->addAction("&Preset bar", this,
                                     [this](bool on) { setPresetBarVisible(on); });
    m_presetBarAct->setCheckable(true);
    m_presetBarAct->setToolTip("One button per saved preset across the top, Ctrl+1..9 to match");
    m_dspAct = view->addAction("Strip &DSP knobs", QKeySequence("Ctrl+Shift+D"), this,
                               [this](bool on) { setStripDspVisible(on); });
    m_dspAct->setCheckable(true);
    m_dspAct->setChecked(true);
    m_dspAct->setToolTip("Show or hide Gate, Comp, Audibility, and Low/Mid/High knobs on strips");
    m_recAct = view->addAction("&Tape recorder", QKeySequence("Ctrl+R"), this,
                               [this](bool on) { setRecorderVisible(on); });
    m_recAct->setCheckable(true);
    m_recAct->setChecked(true);
    m_recAct->setToolTip("Show or hide the bottom recorder and player transport bar");
    view->addSeparator();
    {
        auto* zoom = view->addMenu("Interface &size");
        auto* zg = new QActionGroup(this);
        const int cur = QSettings("betterbanana", "gui").value("uiScale", 100).toInt();
        for (int pct : { 100, 125, 150, 175 }) {
            QAction* a = zoom->addAction(QString::number(pct) + "%", this, [this, pct, zg] {
                if (QMessageBox::question(this, "BetterBanana",
                        QString("Restart the mixer window at %1%?\n\n"
                                "The audio engine keeps running, so nothing you "
                                "hear stops.").arg(pct))
                    != QMessageBox::Yes) {
                    const int keep = QSettings("betterbanana", "gui")
                                         .value("uiScale", 100).toInt();
                    for (QAction* other : zg->actions())
                        other->setChecked(other->text() == QString::number(keep) + "%");
                    return;
                }
                QSettings("betterbanana", "gui").setValue("uiScale", pct);
                saveWindowGeometry();
                QProcess::startDetached(QApplication::applicationFilePath(),
                                        QApplication::arguments().mid(1));
                close();
            });
            a->setCheckable(true);
            a->setChecked(pct == cur);
            zg->addAction(a);
        }
        view->addSeparator();
    }
    auto* group = new QActionGroup(this);
    group->setExclusive(true);
    const auto& themes = builtinThemes();
    for (int i = 0; i < themes.size(); ++i) {
        auto* a = view->addAction(themeSwatch(themes[i]), themes[i].name, this,
                                  [this, i] { applyTheme(i); });
        a->setCheckable(true);
        group->addAction(a);
        m_themeActions.push_back(a);
    }

    auto* help = menuBar()->addMenu("&Help");
    help->addAction("&Keyboard and mouse...", this, [this] {
        QMessageBox::information(this, "Keyboard and mouse",
            "Faders and knobs\n"
            "  drag            change the value\n"
            "  Ctrl + drag     fine control\n"
            "  double-click    back to the default (or click gain dB readout -> 0.0 dB)\n"
            "  wheel           step (control must be focused first)\n"
            "  arrows          step, once focused\n"
            "  middle-click    jump straight to a position (faders)\n\n"
            "Strips and buses\n"
            "  \u2026 or right-click EQ/FX  open parametric EQ or Voice FX editor\n"
            "  double/right-click title  rename strip or bus\n"
            "  right-click a device      remember settings for that device\n"
            "  click a meter             clear that column's clip indicator\n\n"
            "Console shortcuts\n"
            "  Ctrl+1..9         load presets\n"
            "  Ctrl+Shift+A      per-app routing\n"
            "  Ctrl+Shift+D      show/hide strip DSP knobs\n"
            "  Ctrl+R            show/hide tape recorder");
    });
    help->addAction("&About BetterBanana", this, &MainWindow::showAbout);
}

QFrame* MainWindow::buildCommandBar()
{
    auto* bar = new QFrame;
    bar->setProperty("role", "toolbar");
    auto* lay = new QHBoxLayout(bar);
    lay->setContentsMargins(bbui::gapM(), bbui::px(5), bbui::gapM(), bbui::px(5));
    lay->setSpacing(bbui::gapM());

    auto makeGroup = [&]() -> std::pair<QFrame*, QHBoxLayout*> {
        auto* f = new QFrame;
        f->setProperty("role", "toolGroup");
        auto* l = new QHBoxLayout(f);
        l->setContentsMargins(bbui::px(4), bbui::px(3), bbui::px(4), bbui::px(3));
        l->setSpacing(bbui::gapXS());
        lay->addWidget(f);
        return { f, l };
    };
    auto addTool = [&](QHBoxLayout* parentLay, const QString& text, const QString& tip, bool checkable) {
        auto* b = new QPushButton(text);
        b->setProperty("role", "toolbtn");
        b->setFixedHeight(bbui::rowH());
        b->setCheckable(checkable);
        b->setToolTip(tip);
        parentLay->addWidget(b);
        return b;
    };

    // --- Brand + live engine telemetry pill -------------------------------
    {
        auto* brand = makeLabel("BETTERBANANA", "brand", Qt::AlignLeft | Qt::AlignVCenter);
        lay->addWidget(brand);
        m_enginePill = makeLabel("Engine...", "enginePill", Qt::AlignCenter);
        m_enginePill->setProperty("live", true);
        lay->addWidget(m_enginePill);
    }

    // --- Studio tools bay -------------------------------------------------
    {
        auto [grp, gl] = makeGroup();
        Q_UNUSED(grp);
        m_toolApps   = addTool(gl, "Apps", "Per-application audio routing (Ctrl+Shift+A)", false);
        m_toolStream = addTool(gl, "Stream", "Discord screen-share stream bus & auto-level", true);
        m_toolDuck   = addTool(gl, "Duck", "Sidechain ducking (Ctrl+D)", true);
        m_toolAlign  = addTool(gl, "Align", "Time alignment & Bluetooth latency sync (Ctrl+T)", false);
        m_toolCheck  = addTool(gl, "Check", "Check setup for hidden routing or latency issues", false);

        connect(m_toolApps, &QPushButton::clicked, this, &MainWindow::openAppsDialog);
        connect(m_toolStream, &QPushButton::clicked, this, [this] {
            openStreamDialog();
            refreshToolbarState();
        });
        connect(m_toolDuck, &QPushButton::clicked, this, [this] {
            openDuckDialog();
            refreshToolbarState();
        });
        connect(m_toolAlign, &QPushButton::clicked, this, &MainWindow::openAlignDialog);
        connect(m_toolCheck, &QPushButton::clicked, this, &MainWindow::openDiagnoseDialog);
    }

    // --- Carla LV2 Vocal Rack bay -----------------------------------------
    {
        auto [grp, vl] = makeGroup();
        Q_UNUSED(grp);
        m_vocalBtn = new QPushButton("Vocal Chain");
        m_vocalBtn->setCheckable(true);
        m_vocalBtn->setProperty("role", "eq");
        m_vocalBtn->setFixedHeight(bbui::rowH());
        m_vocalBtn->setToolTip("Start/stop the Carla LV2 vocal chain on Cable 2 (HW IN 3).\n"
                               "Left-click: toggle service (+ auto-switch mic routing).\n"
                               "Right-click: options.");
        m_vocalBtn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_vocalBtn, &QPushButton::clicked, this, &MainWindow::toggleVocalChain);
        connect(m_vocalBtn, &QPushButton::customContextMenuRequested, this,
                [this](const QPoint& pos) { showVocalMenu(m_vocalBtn->mapToGlobal(pos)); });
        vl->addWidget(m_vocalBtn);

        m_vocalPreset = new QComboBox;
        m_vocalPreset->setFixedHeight(bbui::rowH());
        m_vocalPreset->setMinimumWidth(bbui::px(130));
        m_vocalPreset->setToolTip("Switch vocal sound preset live (zero audio dropout)");
        for (const QString& pn : VocalDialog::presetNames()) m_vocalPreset->addItem(pn, pn);
        m_vocalPreset->insertSeparator(m_vocalPreset->count());
        m_vocalPreset->addItem("(Custom)", QStringLiteral("Custom"));
        connect(m_vocalPreset, &QComboBox::currentIndexChanged, this, [this] {
            const QString name = m_vocalPreset->currentData().toString();
            if (name == QLatin1String("Custom") || name.isEmpty()) return;
            VocalDialog::sendPresetAsync(name, this, [this, name](bool ok, const QString& err) {
                if (ok) say(QString("Vocal preset: %1").arg(name), 3500);
                else    say("Could not switch vocal preset: " + err, 5000);
            });
        });
        vl->addWidget(m_vocalPreset);

        m_vocalGuiBtn = new QPushButton("Tune...");
        m_vocalGuiBtn->setProperty("role", "preset");
        m_vocalGuiBtn->setFixedHeight(bbui::rowH());
        m_vocalGuiBtn->setToolTip("Open Vocal Rack Studio (Gate, Trim, Compression, De-Esser, Plate Reverb, Auto-Tune & live meters)");
        connect(m_vocalGuiBtn, &QPushButton::clicked, this, &MainWindow::openVocalDialog);
        vl->addWidget(m_vocalGuiBtn);
    }

    lay->addStretch(1);

    // --- Alerts & View bay ------------------------------------------------
    m_clipBtn = new QPushButton("Clips");
    m_clipBtn->setProperty("role", "clipbtn");
    m_clipBtn->setCheckable(true);
    m_clipBtn->setFixedHeight(bbui::rowH());
    m_clipBtn->setEnabled(false);
    m_clipBtn->setToolTip("Click to clear all latched clip indicators");
    connect(m_clipBtn, &QPushButton::clicked, this, [this] {
        send_cmd(m_shm, kCmdClearClip);
        refreshToolbarState();
    });
    lay->addWidget(m_clipBtn);

    {
        auto [grp, viewL] = makeGroup();
        Q_UNUSED(grp);
        m_dspToggleBtn = addTool(viewL, "DSP", "Show/hide Gate, Comp, Audibility, and Tone EQ knobs (Ctrl+Shift+D)", true);
        m_dspToggleBtn->setChecked(true);
        connect(m_dspToggleBtn, &QPushButton::toggled, this, &MainWindow::setStripDspVisible);

        m_recToggleBtn = addTool(viewL, "Recorder", "Show/hide bottom tape recorder & player (Ctrl+R)", true);
        m_recToggleBtn->setChecked(true);
        connect(m_recToggleBtn, &QPushButton::toggled, this, &MainWindow::setRecorderVisible);
    }

    return bar;
}

void MainWindow::setUiMode(bool fluid)
{
    m_fluidMode = fluid;
    QSettings("betterbanana", "gui").setValue("view/uiMode", fluid ? "fluid" : "classic");
    if (m_fluidModeAct && m_fluidModeAct->isChecked() != fluid) {
        QSignalBlocker b(m_fluidModeAct);
        m_fluidModeAct->setChecked(fluid);
    }
    if (m_viewStack) m_viewStack->setCurrentIndex(fluid ? 0 : 1);
    menuBar()->setVisible(!fluid);
    statusBar()->setVisible(!fluid);

    if (fluid && m_fluidView) {
        const bool showDeck = QSettings("betterbanana", "gui").value("view/fluidRecorder", false).toBool();
        if (m_recContainer) m_recContainer->setVisible(showDeck);
        m_fluidView->setRecorderButtonChecked(showDeck);
        setMinimumSize(m_fluidView->minimumRecommendedSize());
        m_fluidView->syncFromShm();
        m_fluidView->refreshVocalState();
    } else if (m_central) {
        const bool showRec = QSettings("betterbanana", "gui").value("view/showRecorder", true).toBool();
        if (m_recContainer) m_recContainer->setVisible(showRec);
        QSize need = m_central->minimumSizeHint().expandedTo(m_central->sizeHint());
        if (m_recorder && m_recContainer && m_recContainer->isVisible())
            need.rheight() += m_recorder->sizeHint().height();
        if (m_commandBar) need.rheight() += m_commandBar->sizeHint().height();
        setMinimumSize(qMin(need.width() + bbui::px(4), 1600),
                       qMin(need.height() + bbui::px(24), bbui::px(660)));
        m_layoutDirty = true;
    }
}

void MainWindow::showStudioMenu(const QPoint& globalPos)
{
    QMenu m(this);
    m.addAction("Switch to &Classic Console   (Ctrl+Shift+F)", this, [this] {
        setUiMode(false);
    });
    m.addSeparator();
    m.addAction("&Applications Router...", this, &MainWindow::openAppsDialog);
    m.addAction("Discord &Stream Setup...", this, &MainWindow::openStreamDialog);
    m.addAction("Sidechain &Ducking...", this, &MainWindow::openDuckDialog);
    m.addAction("&Time Alignment...", this, &MainWindow::openAlignDialog);
    m.addAction("&Check Setup...", this, &MainWindow::openDiagnoseDialog);
    m.addAction("&VBAN Streams...", this, &MainWindow::openVbanDialog);
    m.addAction("Full &Vocal Chain Rack...", this, &MainWindow::openVocalDialog);
    m.addAction("Open &Carla Rack UI...", this, &MainWindow::openVocalRackUi);

    m.addSeparator();
    auto* themeMenu = m.addMenu("&Theme");
    const auto& themes = builtinThemes();
    for (int i = 0; i < themes.size(); ++i) {
        QAction* a = themeMenu->addAction(themeSwatch(themes[i]), themes[i].name, this,
                                          [this, i] { applyTheme(i); });
        a->setCheckable(true);
        a->setChecked(i == themeIndex());
    }

    auto* presets = m.addMenu("Mix &Presets");
    presets->addAction("&Save Mix Preset...", this, &MainWindow::savePresetAs);
    presets->addAction("&Load Mix Preset...", this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Load preset",
                              QString::fromStdString(presets_path()), "Presets (*.bbp)");
        if (!f.isEmpty() && loadPresetFile(f)) say("Loaded " + QFileInfo(f).completeBaseName());
    });
    const QStringList files = QDir(QString::fromStdString(presets_path()))
                                  .entryList({ "*.bbp" }, QDir::Files, QDir::Name);
    if (!files.isEmpty()) {
        presets->addSeparator();
        for (const QString& f : files) {
            const QString name = QFileInfo(f).completeBaseName();
            const QString path = QString::fromStdString(preset_path_for(name.toStdString()));
            QAction* a = presets->addAction(name, this, [this, name, path] {
                if (loadPresetFile(path)) say("Loaded \"" + name + "\"");
            });
            a->setCheckable(true);
            a->setChecked(name == m_presetName);
        }
    }

    m.addSeparator();
    m.addAction("&Refresh Devices", this, &MainWindow::refreshDevices);
    m.addAction(m_engineLive ? "Rest&art Audio Engine..." : "St&art Audio Engine...",
                this, &MainWindow::restartEngine);
    m.addAction("&About BetterBanana", this, &MainWindow::showAbout);
    m.exec(globalPos);
}

void MainWindow::showThemeMenu(const QPoint& globalPos)
{
    QMenu m(this);
    const auto& themes = builtinThemes();
    bool addedLightSep = false;
    for (int i = 0; i < themes.size(); ++i) {
        if (i > 0 && !themes[i].dark && !addedLightSep && themes[i - 1].dark) {
            m.addSeparator();
            addedLightSep = true;
        }
        QAction* a = m.addAction(themeSwatch(themes[i]), themes[i].name, this, [this, i] {
            applyTheme(i);
            say(QString("Theme \u2192 %1").arg(theme().name), 2200);
        });
        a->setCheckable(true);
        a->setChecked(i == themeIndex());
    }
    m.exec(globalPos);
}

void MainWindow::setStripDspVisible(bool on)
{
    QSettings("betterbanana", "gui").setValue("view/showStripDsp", on);
    if (m_dspAct && m_dspAct->isChecked() != on) {
        QSignalBlocker blk(m_dspAct);
        m_dspAct->setChecked(on);
    }
    if (m_dspToggleBtn && m_dspToggleBtn->isChecked() != on) {
        QSignalBlocker blk(m_dspToggleBtn);
        m_dspToggleBtn->setChecked(on);
    }
    for (auto* s : m_strips) s->setDspVisible(on);
    m_consoleChrome = 0;
    m_layoutDirty = true;
}

void MainWindow::setRecorderVisible(bool on)
{
    QSettings("betterbanana", "gui").setValue(m_fluidMode ? "view/fluidRecorder" : "view/showRecorder", on);
    if (m_recAct && m_recAct->isChecked() != on) {
        QSignalBlocker blk(m_recAct);
        m_recAct->setChecked(on);
    }
    if (m_recToggleBtn && m_recToggleBtn->isChecked() != on) {
        QSignalBlocker blk(m_recToggleBtn);
        m_recToggleBtn->setChecked(on);
    }
    if (m_recContainer) m_recContainer->setVisible(on);
    if (m_fluidView) m_fluidView->setRecorderButtonChecked(on);
    m_consoleChrome = 0;
    m_layoutDirty = true;
}

void MainWindow::refreshToolbarState()
{
    if (!m_shm || !shm_compatible(m_shm)) return;

    if (m_toolStream) {
        const bool sb = m_shm->stream.bus.load(std::memory_order_relaxed) >= 0;
        if (m_toolStream->isChecked() != sb) {
            QSignalBlocker blk(m_toolStream);
            m_toolStream->setChecked(sb);
        }
    }
    if (m_toolDuck) {
        const bool duckOn = m_shm->duck_enabled.load(std::memory_order_relaxed) != 0;
        if (m_toolDuck->isChecked() != duckOn) {
            QSignalBlocker blk(m_toolDuck);
            m_toolDuck->setChecked(duckOn);
        }
    }
    if (m_clipBtn) {
        bool anyClip = false;
        for (int i = 0; i < kStrips && !anyClip; ++i)
            anyClip = m_shm->meters.strip_clip[i].load(std::memory_order_relaxed) != 0;
        for (int b = 0; b < kBuses && !anyClip; ++b)
            anyClip = m_shm->meters.bus_clip[b].load(std::memory_order_relaxed) != 0;
        if (m_clipBtn->isChecked() != anyClip) {
            QSignalBlocker blk(m_clipBtn);
            m_clipBtn->setChecked(anyClip);
        }
        if (m_clipBtn->isEnabled() != anyClip) m_clipBtn->setEnabled(anyClip);
        const QString clipTxt = anyClip ? QStringLiteral("Clear Clips") : QStringLiteral("Clips");
        if (m_clipBtn->text() != clipTxt) m_clipBtn->setText(clipTxt);
    }
    if (m_recToggleBtn) {
        const int st = m_shm->rec.state.load(std::memory_order_relaxed);
        const bool hidden = m_recContainer && m_recContainer->isHidden();
        QString rt = QStringLiteral("Recorder");
        if (hidden && st == kRecRecording) rt = QStringLiteral("Recorder \u25CF");
        else if (hidden && st == kRecPlaying) rt = QStringLiteral("Recorder \u25B6");
        if (m_recToggleBtn->text() != rt) m_recToggleBtn->setText(rt);
    }
}

void MainWindow::populateStartupMenu(QMenu* menu)
{
    menu->clear();
    const QString cur = QString::fromStdString(startup_preset_name());
    auto* group = new QActionGroup(menu);
    group->setExclusive(true);

    QAction* none = menu->addAction("(none - start with a default mixer)", this, [this] {
        set_startup_preset_name(std::string());
        say("The engine will start with a default mixer");
    });
    none->setCheckable(true);
    none->setChecked(cur.isEmpty());
    group->addAction(none);

    QDir dir(QString::fromStdString(presets_path()));
    const QStringList files = dir.entryList({ "*.bbp" }, QDir::Files, QDir::Name);
    if (files.isEmpty()) {
        QAction* a = menu->addAction("no presets saved yet  (Preset -> Save preset...)");
        a->setEnabled(false);
        return;
    }
    menu->addSeparator();
    bool matched = false;
    for (const QString& f : files) {
        const QString name = QFileInfo(f).completeBaseName();
        QAction* a = menu->addAction(name, this, [this, name] {
            set_startup_preset_name(name.toStdString());
            say("\"" + name + "\" will load when the engine starts", 6000);
        });
        a->setCheckable(true);
        a->setChecked(name == cur);
        if (name == cur) matched = true;
        group->addAction(a);
    }
    if (!cur.isEmpty() && !matched) {
        menu->addSeparator();
        QAction* a = menu->addAction(cur);
        a->setCheckable(true);
        a->setChecked(true);
        a->setEnabled(false);
        group->addAction(a);
    }
}

void MainWindow::refreshAutostart()
{
    if (!m_autoEngine || !m_autoGui) return;
    {
        QSignalBlocker b(m_autoGui);
        m_autoGui->setChecked(guiAutostart());
    }
    const uint32_t round = ++m_autoRound;
    runProcAsync("systemctl", { "--user", "is-enabled", kEngineUnit }, this,
                 [this, round](int, const QString& out, const QString&) {
        if (round != m_autoRound || !m_autoEngine) return;
        const QString s = out.trimmed();
        const bool installed = !s.isEmpty() && s != "not-found";
        const bool enabled   = (s == "enabled");
        QSignalBlocker b(m_autoEngine);
        m_autoEngine->setEnabled(installed);
        m_autoEngine->setChecked(installed && enabled);
        m_autoEngine->setToolTip(installed
            ? "Run the audio engine as a systemd user service from login onward"
            : "Not available: run 'make install' so the service unit exists");
    }, 2000);
}

void MainWindow::applyTheme(int index)
{
    setThemeIndex(index);
    qApp->setPalette(themePalette(theme()));
    qApp->setStyleSheet(buildStyleSheet(theme()));
    if (index >= 0 && index < m_themeActions.size()) m_themeActions[index]->setChecked(true);
    QSettings("betterbanana", "gui").setValue("theme", index);
    if (m_fluidView) m_fluidView->applyThemeStyles();
    for (QWidget* w : findChildren<QWidget*>()) w->update();
    update();
    m_layoutDirty = true;
}

void MainWindow::readRouting()
{
    char hw[kHwStrips][kNameLen], out[kPhysBuses][kNameLen];
    uint32_t seq = 0;
    bool ok = false;
    for (int t = 0; t < 16 && !ok; ++t) ok = routing_read(m_shm->routing, seq, hw, out);
    if (!ok) return;
    for (int i = 0; i < kHwStrips; ++i) {
        m_hwIn[i] = QString::fromUtf8(hw[i]);
        m_strips[i]->setDeviceValue(m_hwIn[i]);
    }
    for (int b = 0; b < kPhysBuses; ++b) {
        m_busOut[b] = QString::fromUtf8(out[b]);
        m_buses[b]->setDeviceValue(m_busOut[b]);
    }
    if (m_fluidView) {
        m_fluidView->setCurrentDevices(m_hwIn, m_busOut);
        m_fluidView->syncFromShm();
    }
}

// --- Undo -------------------------------------------------------------------
static constexpr int kUndoDepth = 64;

void MainWindow::snapshotTick()
{
    const QByteArray cur = QByteArray::fromStdString(preset_serialize(m_shm));
    if (cur != m_seen) { m_seen = cur; return; }
    if (cur == m_committed) return;
    m_undo.append(m_committed);
    if (m_undo.size() > kUndoDepth) m_undo.removeFirst();
    m_redo.clear();
    m_committed = cur;
    refreshUndoActions();
    if (!m_dirty && !m_presetName.isEmpty()) { m_dirty = true; refreshTitle(); }
}

void MainWindow::applyState(const QByteArray& text)
{
    VbanOutCfg outBefore[kVbanStreams] = {}, outAfter[kVbanStreams] = {};
    VbanInCfg  inBefore[kVbanStreams]  = {}, inAfter[kVbanStreams]  = {};
    const bool hadVban = vban_read(m_shm->vban, outBefore, inBefore);
    preset_deserialize(m_shm, text.toStdString());
    const bool hasVban = vban_read(m_shm->vban, outAfter, inAfter);
    if (!hadVban || !hasVban
        || std::memcmp(outBefore, outAfter, sizeof(outBefore)) != 0
        || std::memcmp(inBefore,  inAfter,  sizeof(inBefore))  != 0) {
        send_cmd(m_shm, kCmdVbanReload);
    }
    for (auto* s : m_strips) s->pullFromShm();
    for (auto* b : m_buses)  b->pullFromShm();
    readRouting();
    m_committed = m_seen = text;
    refreshUndoActions();
}

void MainWindow::undo()
{
    if (m_undo.isEmpty()) { say("Nothing to undo"); return; }
    m_redo.append(m_committed);
    applyState(m_undo.takeLast());
    m_dirty = !m_presetName.isEmpty() && (m_committed != m_cleanState);
    refreshTitle();
    say(QString("Undone  (%1 step%2 left)")
            .arg(m_undo.size()).arg(m_undo.size() == 1 ? "" : "s"));
}

void MainWindow::redo()
{
    if (m_redo.isEmpty()) { say("Nothing to redo"); return; }
    m_undo.append(m_committed);
    applyState(m_redo.takeLast());
    m_dirty = !m_presetName.isEmpty() && (m_committed != m_cleanState);
    refreshTitle();
    say("Redone");
}

void MainWindow::refreshUndoActions()
{
    if (m_undoAct) m_undoAct->setEnabled(!m_undo.isEmpty());
    if (m_redoAct) m_redoAct->setEnabled(!m_redo.isEmpty());
}

void MainWindow::commitAsSettled()
{
    m_undo.append(m_committed);
    if (m_undo.size() > kUndoDepth) m_undo.removeFirst();
    m_redo.clear();
    m_committed = m_seen = QByteArray::fromStdString(preset_serialize(m_shm));
    refreshUndoActions();
}

// --- Preset bar -------------------------------------------------------------
bool MainWindow::loadPresetFile(const QString& path)
{
    if (!load_preset(m_shm, path.toUtf8().constData())) {
        say("Could not read " + path, 6000);
        return false;
    }
    send_cmd(m_shm, kCmdVbanReload);
    for (auto* w : m_strips) w->pullFromShm();
    for (auto* w : m_buses)  w->pullFromShm();
    readRouting();
    m_presetName = QFileInfo(path).completeBaseName();
    m_dirty = false;
    commitAsSettled();
    m_cleanState = m_committed;
    refreshTitle();
    rebuildPresetBar();
    QTimer::singleShot(800, this, &MainWindow::reportMissingDevices);
    return true;
}

void MainWindow::savePresetAs()
{
    QDir().mkpath(QString::fromStdString(presets_path()));
    QString f = QFileDialog::getSaveFileName(this, "Save preset",
                    QString::fromStdString(presets_path()), "Presets (*.bbp)");
    if (f.isEmpty()) return;
    if (!f.endsWith(".bbp")) f += ".bbp";
    if (!save_preset(m_shm, f.toUtf8().constData())) {
        QMessageBox::warning(this, "BetterBanana", "Could not write " + f);
        return;
    }
    m_presetName = QFileInfo(f).completeBaseName();
    m_dirty = false;
    m_cleanState = m_committed = m_seen = QByteArray::fromStdString(preset_serialize(m_shm));
    refreshUndoActions();
    refreshTitle();
    rebuildPresetBar();
    say("Saved " + f);
    if (!startup_preset_name().empty()) return;
    const QString name = QFileInfo(f).completeBaseName();
    if (QMessageBox::question(this, "BetterBanana",
            QString("Load \"%1\" whenever the audio engine starts?\n\n"
                    "Nothing is set at the moment, so the engine currently "
                    "comes up with a default mixer. You can change this "
                    "later under Preset -> Load on startup.").arg(name))
        != QMessageBox::Yes) return;
    set_startup_preset_name(QFileInfo(f).absoluteFilePath() ==
                            QString::fromStdString(preset_path_for(name.toStdString()))
                            ? name.toStdString()
                            : f.toStdString());
    say("\"" + name + "\" will load when the engine starts", 6000);
}

void MainWindow::presetMenu(QWidget* anchor, const QString& name,
                            const QString& path, const QPoint& pos)
{
    const bool isStartup = QString::fromStdString(startup_preset_name()) == name;

    QMenu m;
    m.addAction("&Load", this, [this, name, path] {
        if (loadPresetFile(path)) say("Loaded \"" + name + "\"");
    });
    m.addAction("&Overwrite with the current mix", this, [this, name, path] {
        if (QMessageBox::question(this, "BetterBanana",
                QString("Replace \"%1\" with the mixer as it is now?").arg(name))
            != QMessageBox::Yes) return;
        if (!save_preset(m_shm, path.toUtf8().constData())) {
            QMessageBox::warning(this, "BetterBanana", "Could not write " + path);
            return;
        }
        m_presetName = name;
        m_dirty = false;
        m_cleanState = m_committed = m_seen = QByteArray::fromStdString(preset_serialize(m_shm));
        refreshUndoActions();
        refreshTitle();
        rebuildPresetBar();
        say("\"" + name + "\" updated");
    });
    QAction* boot = m.addAction("Load when the engine &starts", this,
                                [this, name, isStartup] {
        set_startup_preset_name(isStartup ? std::string() : name.toStdString());
        say(isStartup ? "The engine will start with a default mixer"
                      : "\"" + name + "\" will load when the engine starts", 6000);
    });
    boot->setCheckable(true);
    boot->setChecked(isStartup);
    m.addSeparator();
    QAction* del = m.addAction("&Delete...", this, [this, name, path, isStartup] {
        if (QMessageBox::question(this, "BetterBanana",
                QString("Delete the preset \"%1\"?%2\n\nThe mixer keeps playing "
                        "exactly as it is; only the saved file goes.")
                    .arg(name, isStartup
                        ? "\n\nIt is also what the engine loads at startup, so "
                          "that choice is cleared and the engine will come up with "
                          "a default mixer."
                        : ""))
            != QMessageBox::Yes) return;
        if (!QFile::remove(path)) {
            QMessageBox::warning(this, "BetterBanana", "Could not delete " + path);
            return;
        }
        if (isStartup) set_startup_preset_name(std::string());
        if (m_presetName == name) { m_dirty = true; refreshTitle(); }
        rebuildPresetBar();
        say("Deleted \"" + name + "\"");
    });
    del->setProperty("cta", "danger");
    m.exec(anchor->mapToGlobal(pos));
}

void MainWindow::setPresetBarVisible(bool on)
{
    QSettings("betterbanana", "gui").setValue("presetBar", on);
    if (m_presetBarAct) m_presetBarAct->setChecked(on);
    if (m_presetBar) m_presetBar->setVisible(on);
    m_layoutDirty = true;
}

void MainWindow::rebuildPresetBar()
{
    if (!m_presetLay) return;
    while (QLayoutItem* it = m_presetLay->takeAt(0)) {
        if (QWidget* w = it->widget()) w->deleteLater();
        delete it;
    }
    m_presetOrder.clear();

    const QString dir = QString::fromStdString(presets_path());
    const QStringList files = QDir(dir).entryList({ "*.bbp" }, QDir::Files, QDir::Name);

    auto* cap = new QLabel("MIX PRESETS");
    cap->setProperty("role", "tag");
    m_presetLay->addWidget(cap);

    if (files.isEmpty()) {
        auto* none = new QLabel("nothing saved yet");
        none->setProperty("role", "caption");
        m_presetLay->addWidget(none);
    }

    const int shown = qMin(files.size(), 9);
    for (int i = 0; i < shown; ++i) {
        const QString name = QFileInfo(files[i]).completeBaseName();
        m_presetOrder << name;
        auto* b = new QPushButton(name);
        b->setProperty("role", "preset");
        b->setCheckable(true);
        b->setChecked(name == m_presetName);
        b->setToolTip(QString("Load \"%1\"   (Ctrl+%2)\nRight-click for more")
                          .arg(name).arg(i + 1));
        const QString path = QString::fromStdString(preset_path_for(name.toStdString()));
        connect(b, &QPushButton::clicked, this, [this, name, path] {
            if (loadPresetFile(path)) say("Loaded \"" + name + "\"");
            else rebuildPresetBar();
        });
        b->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(b, &QPushButton::customContextMenuRequested, this,
                [this, b, name, path](const QPoint& pos) { presetMenu(b, name, path, pos); });
        m_presetLay->addWidget(b);
    }
    if (files.size() > shown) {
        auto* more = new QLabel(QString("+%1 more").arg(files.size() - shown));
        more->setProperty("role", "caption");
        more->setToolTip("Preset -> Load preset... reaches all of them");
        m_presetLay->addWidget(more);
    }

    m_presetLay->addStretch(1);
    auto* add = new QPushButton("Save as...");
    add->setProperty("role", "preset");
    add->setToolTip("Save the mixer as it is now under a new name");
    connect(add, &QPushButton::clicked, this, [this] { savePresetAs(); });
    m_presetLay->addWidget(add);
}

// --- Engine restart ---------------------------------------------------------
void MainWindow::finishRestartEngine(bool resumeTimer)
{
    hold_health_watchdog(0);
    QGuiApplication::restoreOverrideCursor();
    menuBar()->setEnabled(true);
    m_restarting = false;
    m_enginePid = m_shm->engine_pid.load();
    if (!resumeTimer) return;
    m_lastHeartbeat = m_shm->engine_heartbeat.load();
    m_stallTicks = 0;
    m_timer->start(33);
}

void MainWindow::restartEngine()
{
    if (m_restarting) return;

    const pid_t old = (pid_t)m_shm->engine_pid.load();
    const bool live = m_engineLive && pidAlive(old);

    QMessageBox ask(this);
    ask.setWindowTitle("BetterBanana");
    ask.setIcon(QMessageBox::Question);
    ask.setText(live ? "<b>Restart the audio engine?</b>"
                     : "<b>Start the audio engine?</b>");
    ask.setInformativeText(live
        ? "Sound stops for a second or two. BetterBanana's virtual devices leave "
          "the graph and come back, so anything playing into one needs a moment - "
          "and an application that was pointed at a BetterBanana device by hand, "
          "rather than by a remembered rule, may land somewhere else.\n\n"
          "This window keeps running."
        : "Nothing is being mixed at the moment. Starting the engine puts the "
          "virtual devices back into the graph.");
    QCheckBox* keep = nullptr;
    if (live) {
        keep = new QCheckBox("Put the current mix back afterwards");
        keep->setChecked(true);
        keep->setToolTip("Otherwise the engine comes up with the preset named under "
                         "Preset -> Load on startup");
        ask.setCheckBox(keep);
    }
    QPushButton* go = ask.addButton(live ? "Restart" : "Start", QMessageBox::AcceptRole);
    go->setProperty("cta", "primary");
    ask.addButton("Cancel", QMessageBox::RejectRole);
    ask.setDefaultButton(go);
    ask.exec();
    if (ask.clickedButton() != go) return;

    const bool restore = live && keep->isChecked();
    const QByteArray before = QByteArray::fromStdString(preset_serialize(m_shm));

    m_restarting = true;
    m_timer->stop();
    m_recovered.clear();
    m_offer->setVisible(false);
    menuBar()->setEnabled(false);
    QGuiApplication::setOverrideCursor(Qt::BusyCursor);
    hold_health_watchdog(45);
    m_alert->setText(live ? "Restarting the audio engine..."
                          : "Starting the audio engine...");
    m_alert->setVisible(true);

    struct RestartCtx {
        pid_t      oldPid = 0;
        bool       live = false;
        bool       restore = false;
        QByteArray before;
        bool       unit = false;
        bool       viaSystemd = false;
        QString    bin;
        pid_t      fresh = 0;
        uint32_t   h0 = 0;
        QElapsedTimer elapsed;
    };
    auto ctx = std::make_shared<RestartCtx>();
    ctx->oldPid = old;
    ctx->live = live;
    ctx->restore = restore;
    ctx->before = before;
    ctx->elapsed.start();

    auto startPollingHeartbeat = [this, ctx](int launchCode) {
        if (launchCode != 0) {
            m_alert->setText("The audio engine did not come back.");
            const bool kept = ctx->restore && shm_compatible(m_shm);
            if (kept) applyState(ctx->before);
            finishRestartEngine(true);
            QMessageBox::warning(this, "BetterBanana",
                QString("The engine did not come back.%1\n\nWhat stopped it is in "
                        "its log:\n    systemctl --user status betterbanana-engine\n"
                        "    journalctl --user -u betterbanana-engine -n 50")
                    .arg(kept ? "\n\nYour mix is still in this window, and "
                                "Preset -> Save preset will write it out." : ""));
            return;
        }

        ctx->elapsed.restart();
        ctx->h0 = m_shm->engine_heartbeat.load();
        auto* poll = new QTimer(this);
        poll->setInterval(50);
        connect(poll, &QTimer::timeout, this, [this, ctx, poll]() {
            if (ctx->fresh == 0) {
                const pid_t p = (pid_t)m_shm->engine_pid.load();
                if (p > 0 && p != ctx->oldPid && pidAlive(p)) {
                    ctx->fresh = p;
                } else if (ctx->elapsed.elapsed() >= 15000) {
                    poll->stop();
                    poll->deleteLater();
                    m_alert->setText("The audio engine did not come back.");
                    const bool kept = ctx->restore && shm_compatible(m_shm);
                    if (kept) applyState(ctx->before);
                    finishRestartEngine(true);
                    QMessageBox::warning(this, "BetterBanana",
                        QString("The engine did not come back.%1\n\nWhat stopped it is in "
                                "its log:\n    systemctl --user status betterbanana-engine\n"
                                "    journalctl --user -u betterbanana-engine -n 50")
                            .arg(kept ? "\n\nYour mix is still in this window, and "
                                        "Preset -> Save preset will write it out." : ""));
                    return;
                } else {
                    return;
                }
            }

            if (m_shm->engine_heartbeat.load() != ctx->h0) {
                poll->stop();
                poll->deleteLater();

                if (!shm_compatible(m_shm)) {
                    finishRestartEngine(false);
                    QMessageBox box(this);
                    box.setWindowTitle("BetterBanana");
                    box.setIcon(QMessageBox::Warning);
                    box.setText("<b>The engine that came back is a different build.</b>");
                    box.setInformativeText(
                        QString("It speaks protocol v%1 and this window speaks v%2, so the "
                                "window has to be reopened before it can be trusted with "
                                "what the engine says.")
                            .arg(m_shm->version.load()).arg(kVersion));
                    QPushButton* again = box.addButton("Reopen the mixer", QMessageBox::AcceptRole);
                    again->setProperty("cta", "primary");
                    box.addButton("Quit", QMessageBox::RejectRole);
                    box.setDefaultButton(again);
                    box.exec();
                    saveWindowGeometry();
                    if (box.clickedButton() == again)
                        QProcess::startDetached(QApplication::applicationFilePath(),
                                                QApplication::arguments().mid(1));
                    qApp->quit();
                    return;
                }

                refreshDevicesAsync([this, ctx]() {
                    if (ctx->restore) {
                        applyState(ctx->before);
                        m_dirty = !m_presetName.isEmpty() && (m_committed != m_cleanState);
                        refreshTitle();
                    } else {
                        m_committed = ctx->before;
                        commitAsSettled();
                        m_cleanState = m_committed;
                        const std::string want = startup_preset_name();
                        m_presetName = want.empty()
                            ? QString()
                            : QFileInfo(QString::fromStdString(want)).completeBaseName();
                        m_dirty = false;
                        refreshTitle();
                        rebuildPresetBar();
                        for (auto* w : m_strips) w->pullFromShm();
                        for (auto* w : m_buses)  w->pullFromShm();
                        readRouting();
                    }
                    m_alert->setVisible(false);
                    m_alert->setText(QString());
                    finishRestartEngine(true);
                    refreshCardStates();
                    const QString what = QString("Audio engine %1 (pid %2)")
                                             .arg(ctx->live ? "restarted" : "started")
                                             .arg(ctx->fresh);
                    say(ctx->restore         ? what + ", and your mix is back"
                        : m_presetName.isEmpty() ? what + " with a default mixer"
                                                 : what + QString(" from \"%1\"").arg(m_presetName),
                        8000);
                    QTimer::singleShot(1500, this, &MainWindow::reportMissingDevices);
                });
                return;
            }

            if (ctx->elapsed.elapsed() >= 25000) {
                poll->stop();
                poll->deleteLater();
                m_alert->setText("The audio engine did not come back.");
                const bool kept = ctx->restore && shm_compatible(m_shm);
                if (kept) applyState(ctx->before);
                finishRestartEngine(true);
                QMessageBox::warning(this, "BetterBanana",
                    QString("The engine did not come back.%1\n\nWhat stopped it is in "
                            "its log:\n    systemctl --user status betterbanana-engine\n"
                            "    journalctl --user -u betterbanana-engine -n 50")
                        .arg(kept ? "\n\nYour mix is still in this window, and "
                                    "Preset -> Save preset will write it out." : ""));
            }
        });
        poll->start();
    };

    auto launchAfterUnitCheck = [this, ctx, startPollingHeartbeat]() {
        if (ctx->viaSystemd) {
            runProcAsync("systemctl", { "--user", "restart", kEngineUnit }, this,
                         [startPollingHeartbeat](int code, const QString&, const QString&) {
                startPollingHeartbeat(code);
            }, 45000);
            return;
        }
        auto startEngine = [this, ctx, startPollingHeartbeat]() {
            if (ctx->unit) {
                runProcAsync("systemctl", { "--user", "start", kEngineUnit }, this,
                             [startPollingHeartbeat](int code, const QString&, const QString&) {
                    startPollingHeartbeat(code);
                }, 45000);
            } else {
                const int code = QProcess::startDetached(ctx->bin, {}) ? 0 : 1;
                startPollingHeartbeat(code);
            }
        };
        if (pidAlive(ctx->oldPid)) {
            ::kill(ctx->oldPid, SIGTERM);
            ctx->elapsed.restart();
            auto* stopWait = new QTimer(this);
            stopWait->setInterval(50);
            connect(stopWait, &QTimer::timeout, this, [this, ctx, stopWait, startEngine]() {
                if (!pidAlive(ctx->oldPid)) {
                    stopWait->stop();
                    stopWait->deleteLater();
                    startEngine();
                } else if (ctx->elapsed.elapsed() >= 5000) {
                    stopWait->stop();
                    stopWait->deleteLater();
                    m_alert->setVisible(false);
                    m_alert->setText(QString());
                    finishRestartEngine(true);
                    QMessageBox::warning(this, "BetterBanana",
                        QString("The running engine (pid %1) did not stop, so it was "
                                "left alone.\n\nStop it by hand and try again:\n"
                                "    bb-ctl quit").arg(ctx->oldPid));
                }
            });
            stopWait->start();
        } else {
            startEngine();
        }
    };

    runProcAsync("systemctl", { "--user", "is-enabled", kEngineUnit }, this,
                 [this, ctx, launchAfterUnitCheck](int, const QString& out1, const QString&) {
        const QString s1 = out1.trimmed();
        ctx->unit = !s1.isEmpty() && s1 != "not-found";
        ctx->bin = ctx->unit ? QString() : engineBinary();
        if (!ctx->unit && ctx->bin.isEmpty()) {
            m_alert->setVisible(false);
            m_alert->setText(QString());
            finishRestartEngine(true);
            QMessageBox::warning(this, "BetterBanana",
                "bb-engine cannot be found, and there is no service to start it.\n\n"
                "Nothing was changed. Run 'make install' so the systemd user unit "
                "exists, or put bb-engine on PATH.");
            return;
        }
        if (!ctx->unit) {
            ctx->viaSystemd = false;
            launchAfterUnitCheck();
            return;
        }
        runProcAsync("systemctl", { "--user", "is-active", kEngineUnit }, this,
                     [ctx, launchAfterUnitCheck](int, const QString& out2, const QString&) {
            ctx->viaSystemd = (out2.trimmed() == "active");
            launchAfterUnitCheck();
        }, 4000);
    }, 4000);
}

void MainWindow::offerRecoveredMix()
{
    if (m_recovered.isEmpty() || m_restarting) return;
    if (!shm_compatible(m_shm)) { m_recovered.clear(); return; }

    refreshDevicesAsync([this]() {
        if (m_recovered.isEmpty() || m_restarting || !shm_compatible(m_shm)) return;
        const QByteArray now = QByteArray::fromStdString(preset_serialize(m_shm));
        if (now == m_recovered) {
            m_recovered.clear();
            say("The audio engine restarted. Your mix came back unchanged.", 6000);
            return;
        }
        m_offerText->setText("The audio engine restarted on its own, and came back with "
                             "its startup preset. The mix you had is one click away.");
        m_offer->setVisible(true);
        say("The audio engine restarted - your previous mix can be put back", 12000);
    });
}

void MainWindow::applyDeviceStrip(int strip, const QString& device)
{
    if (device.isEmpty() || strip < 0 || strip >= kStrips) return;
    if (!has_strip_for_device(device.toStdString())) return;
    if (!load_strip_for_device(m_shm, strip, device.toStdString())) return;
    m_strips[strip]->pullFromShm();
    say(QString("Restored the settings remembered for %1").arg(device));
}

void MainWindow::reportMissingDevices()
{
    readRouting();
    QStringList missing;
    for (int i = 0; i < kHwStrips; ++i)
        if (m_strips[i]->deviceMissing())
            missing << QString("Input %1  ->  %2").arg(i + 1).arg(m_hwIn[i]);
    for (int b = 0; b < kPhysBuses; ++b)
        if (m_buses[b]->deviceMissing())
            missing << QString("Bus %1  ->  %2").arg(kBusLabel[b], m_busOut[b]);
    if (missing.isEmpty()) return;
    QMessageBox::information(this, "BetterBanana",
        QString("The preset loaded, but %1 device%2 it names %3 not here, so "
                "those are left unconnected:\n\n  %4\n\n"
                "Plug it in and the engine will pick it up, or choose something "
                "else from the drop-down.")
            .arg(missing.size())
            .arg(missing.size() == 1 ? "" : "s")
            .arg(missing.size() == 1 ? "is" : "are")
            .arg(missing.join("\n  ")));
}

void MainWindow::applyDeviceEq(int bus, const QString& device)
{
    if (device.isEmpty()) return;
    const QString name = AutoEqDialog::applyRemembered(m_shm, bus, device);
    if (name.isEmpty()) return;
    m_buses[bus]->pullFromShm();
    say(QString("%1: applied EQ profile \"%2\"").arg(kBusLabel[bus], name));
}

void MainWindow::writeRouting()
{
    ShmWriteLock lk;
    routing_write_begin(m_shm->routing);
    for (int i = 0; i < kHwStrips; ++i) {
        const QByteArray want = m_hwIn[i].toUtf8();
        if (want != QByteArray(m_shm->routing.hw_in[i])) ++m_shm->routing.hw_in_gen[i];
        std::snprintf(m_shm->routing.hw_in[i], kNameLen, "%s", want.constData());
    }
    for (int b = 0; b < kPhysBuses; ++b) {
        const QByteArray want = m_busOut[b].toUtf8();
        if (want != QByteArray(m_shm->routing.bus_out[b])) ++m_shm->routing.bus_out_gen[b];
        std::snprintf(m_shm->routing.bus_out[b], kNameLen, "%s", want.constData());
    }
    routing_write_end(m_shm->routing);
}

void MainWindow::refreshDevices()
{
    refreshDevicesAsync({});
}

void MainWindow::refreshDevicesAsync(std::function<void()> onDone)
{
    struct DevFetch { QString sourcesJson, sinksJson; int pending = 2; };
    auto acc = std::make_shared<DevFetch>();
    const uint32_t round = ++m_devRound;
    auto cb = std::make_shared<std::function<void()>>(std::move(onDone));

    auto finish = [this, acc, round, cb]() {
        if (--acc->pending > 0) return;
        if (round != m_devRound) { if (*cb) (*cb)(); return; }

        QStringList srcIds, srcLabels, sinkIds, sinkLabels;
        for (int c = 0; c < kCables; ++c) {
            srcIds << QString("%1%2").arg(kCablePrefix).arg(c);
            srcLabels << QString("\u2192 BetterBanana Cable %1").arg(c + 1);
        }
        for (const DevEntry& d : parseDevices(acc->sourcesJson, false)) {
            srcIds << d.id;
            srcLabels << d.label;
        }
        for (const DevEntry& d : parseDevices(acc->sinksJson, false)) {
            sinkIds << d.id;
            sinkLabels << d.label;
        }

        for (int i = 0; i < kHwStrips; ++i) m_strips[i]->setDeviceList(srcIds, srcLabels);
        for (int b = 0; b < kPhysBuses; ++b) m_buses[b]->setDeviceList(sinkIds, sinkLabels);
        readRouting();
        if (m_fluidView) {
            QVector<QPair<QString, QString>> srcPairs, sinkPairs;
            srcPairs.reserve(srcIds.size());
            for (int i = 0; i < srcIds.size(); ++i) srcPairs.push_back({ srcIds[i], srcLabels[i] });
            sinkPairs.reserve(sinkIds.size());
            for (int b = 0; b < sinkIds.size(); ++b) sinkPairs.push_back({ sinkIds[b], sinkLabels[b] });
            m_fluidView->setDeviceChoices(srcPairs, sinkPairs, m_hwIn, m_busOut);
        }
        say(QString("%1 capture / %2 playback devices")
                .arg(srcIds.size() - kCables).arg(sinkIds.size()));
        if (*cb) (*cb)();
    };

    pactlAsync({ "-f", "json", "list", "sources" }, this,
               [acc, finish](const QString& o) { acc->sourcesJson = o; finish(); });
    pactlAsync({ "-f", "json", "list", "sinks" }, this,
               [acc, finish](const QString& o) { acc->sinksJson = o; finish(); });
}

void MainWindow::applyAppRules()
{
    if (m_ruleBusy) return;
    m_ruleBusy = true;

    struct Fetch { QString sinks, sinkIn, sourceIn, srcShort, sinkShort; int pending = 5; };
    auto acc = std::make_shared<Fetch>();
    const uint32_t round = ++m_ruleRound;
    auto done = [this, acc, round](const QString&) {
        if (--acc->pending > 0) return;
        if (round != m_ruleRound) return;
        m_ruleBusy = false;
        if (acc->sinks.isEmpty() || acc->sinkIn.isEmpty()) return;
        const bool complete = !acc->sinkShort.isEmpty() && !acc->sourceIn.isEmpty()
                           && !acc->srcShort.isEmpty();
        applyAppRulesWith(acc->sinks, acc->sinkIn, acc->sinkShort,
                          acc->sourceIn, acc->srcShort, complete);
    };
    pactlAsync({ "-f", "json", "list", "sinks" }, this,
               [acc, done](const QString& o) { acc->sinks = o; done(o); });
    pactlAsync({ "-f", "json", "list", "sink-inputs" }, this,
               [acc, done](const QString& o) { acc->sinkIn = o; done(o); });
    pactlAsync({ "list", "short", "sinks" }, this,
               [acc, done](const QString& o) { acc->sinkShort = o; done(o); });
    pactlAsync({ "-f", "json", "list", "source-outputs" }, this,
               [acc, done](const QString& o) { acc->sourceIn = o; done(o); });
    pactlAsync({ "list", "short", "sources" }, this,
               [acc, done](const QString& o) { acc->srcShort = o; done(o); });
}

void MainWindow::applyAppRulesWith(const QString& sinksJson,
                                   const QString& sinkInputs, const QString& sinkShort,
                                   const QString& sourceOutputs, const QString& sourceShort,
                                   bool complete)
{
    const auto outputs = parseDevices(sinksJson, false);
    QStringList outputIds, outputLabels;
    for (const DevEntry& d : outputs) { outputIds << d.id; outputLabels << d.label; }
    for (int b = 0; b < kPhysBuses; ++b) {
        const QString current = m_buses[b]->deviceValue();
        if (m_buses[b]->deviceMissing() && outputIds.contains(current)) {
            m_buses[b]->setDeviceList(outputIds, outputLabels);
            m_buses[b]->setDeviceValue(current);
        }
    }

    QSet<QString> captureOnly, appCapture;
    for (const DevEntry& d : parseDevices(sinksJson, true)) {
        if (d.captureOnly) captureOnly.insert(d.id);
        if (d.appCapture)  appCapture.insert(d.id);
    }

    QSet<int> seen;
    for (bool pb : { true, false }) {
        for (const StreamInfo& s : (pb ? parseStreams(sinkInputs, sinkShort, true)
                                       : parseStreams(sourceOutputs, sourceShort, false))) {
            const int key = pb ? s.index : -(s.index + 1);
            seen.insert(key);
            if (pb && appCapture.contains(s.target)) continue;
            if (m_ruledStreams.contains(key)) continue;
            m_ruledStreams.insert(key);
            const QString want = ruleFor(s.app, pb);
            if (want.isEmpty() || want == s.target) continue;
            if (pb && captureOnly.contains(want)) { setRule(s.app, pb, QString()); continue; }
            pactlAsync({ pb ? "move-sink-input" : "move-source-output",
                         QString::number(s.index), want }, this, [](const QString&) {});
        }
    }
    if (complete) m_ruledStreams.intersect(seen);
}

void MainWindow::watchAlignment()
{
    if (m_versionLost || m_restarting) return;
    float now[kPhysBuses], del[kPhysBuses];
    bool  inc[kPhysBuses];

    char hw[kHwStrips][kNameLen] = {}, bo[kPhysBuses][kNameLen] = {};
    uint32_t seq = 0;
    bool routed = false;
    for (int t = 0; t < 16 && !routed; ++t) routed = routing_read(m_shm->routing, seq, hw, bo);

    bool moved = false;
    for (int b = 0; b < kPhysBuses; ++b) {
        now[b] = m_shm->out_latency_ms[b].load();
        del[b] = m_shm->bus[b].delay_ms.load();
        inc[b] = routed && bo[b][0] && std::strcmp(bo[b], kStreamSinkName) != 0;
        if (m_outLatSeen[b] >= 0.0f && now[b] >= 0.0f &&
            std::fabs(now[b] - m_outLatSeen[b]) > 3.0f) moved = true;
    }

    const float was = arrival_spread_ms(m_outLatSeen, del, kPhysBuses, inc);
    const bool  unchanged = !moved;
    for (int b = 0; b < kPhysBuses; ++b) m_outLatSeen[b] = now[b];
    if (unchanged) return;

    if (!QSettings("betterbanana", "gui").value("align/auto", false).toBool()) return;
    if (!(was >= 0.0f && was <= 1.0f)) return;

    float want[kPhysBuses];
    for (int b = 0; b < kPhysBuses; ++b) want[b] = del[b];
    if (!align_delays(now, want, kPhysBuses, inc)) return;
    for (int b = 0; b < kPhysBuses; ++b)
        if (inc[b] && now[b] >= 0.0f) m_shm->bus[b].delay_ms.store(want[b]);
    say("An output's latency changed - the outputs were lined up again", 8000);
}

void MainWindow::engineVersionChanged()
{
    if (m_versionLost) return;
    m_versionLost = true;
    m_timer->stop();
    m_restarting = true;
    QMessageBox::critical(this, "BetterBanana",
        QString("The audio engine was replaced by a different build.\n\n"
                "This window speaks protocol v%1 and the engine now running does "
                "not, so it can no longer read or change the mix safely - it has "
                "stopped rather than move settings you did not touch.\n\n"
                "Your mix is intact in the engine. Start the mixer again to see it.")
            .arg(kVersion));
    close();
}

void MainWindow::tick()
{
    if (m_restarting) return;

    {
        const int pid = m_shm->engine_pid.load();
        if (pid > 0 && m_enginePid > 0 && pid != m_enginePid) {
            if (!shm_compatible(m_shm)) { engineVersionChanged(); return; }
            if (m_recovered.isEmpty()) m_recovered = m_committed;
            QTimer::singleShot(2000, this, &MainWindow::offerRecoveredMix);
        }
        if (pid > 0) m_enginePid = pid;
    }

    // Engine liveness first: meters and card states read m_engineLive right below.
    const uint32_t hb = m_shm->engine_heartbeat.load(std::memory_order_relaxed);
    if (hb == m_lastHeartbeat) ++m_stallTicks; else m_stallTicks = 0;
    m_lastHeartbeat = hb;
    const bool live = m_stallTicks < 60;
    if (live != m_engineLive) {
        m_engineLive = live;
        m_alert->setText(live ? QString()
                              : "The audio engine has stopped responding. Nothing "
                                "you change here is reaching it - try Engine \u2192 "
                                "Restart audio engine.");
        m_alert->setVisible(!live);
        m_layoutDirty = true;
        refreshCardStates();
    }

    if (++m_alignTicks >= 120) { m_alignTicks = 0; watchAlignment(); }
    if (++m_ruleTicks >= 60)   { m_ruleTicks = 0; applyAppRules(); }
    if (++m_vocalTicks >= 120) { m_vocalTicks = 0; refreshVocalStatus(); }
    if (m_ruleBusy && ++m_ruleWait > 600) { m_ruleWait = 0; m_ruleBusy = false; ++m_ruleRound; }
    if (!m_ruleBusy) m_ruleWait = 0;

    if (m_fluidMode && m_fluidView) {
        m_fluidView->tick(m_engineLive);
    } else if (m_engineLive) {
        for (auto* s : m_strips) s->refreshMeters();
        for (auto* b : m_buses)  b->refreshMeters();
    }
    if (m_recorder && m_recorder->isVisible()) m_recorder->refresh();

    if (++m_syncTicks >= 30) {
        m_syncTicks = 0;
        for (auto* s : m_strips) s->pullFromShm();
        for (auto* b : m_buses)  b->pullFromShm();
        readRouting();
        refreshToolbarState();
    }

    if (++m_undoTicks >= 24) {
        m_undoTicks = 0;
        snapshotTick();
    }

    const QString txt = live
        ? QString("dsp %1%   ·   %2 Hz   ·   engine %3")
              .arg(m_shm->dsp_load.load() / 10.0, 0, 'f', 1)
              .arg(m_shm->samplerate.load())
              .arg(m_shm->engine_pid.load())
        : QString("engine not responding");
    if (m_status->text() != txt) m_status->setText(txt);
    if (m_enginePill) {
        const QString pill = live
            ? QString("\u25CF %1 kHz \u00B7 %2%")
                  .arg(m_shm->samplerate.load() / 1000.0, 0, 'f', 1)
                  .arg(m_shm->dsp_load.load() / 10.0, 0, 'f', 1)
            : QStringLiteral("\u25CB Offline");
        if (m_enginePill->text() != pill) m_enginePill->setText(pill);
        restyle(m_enginePill, "live", live);
    }

    const int tidx = themeIndex();
    if (live != m_statusLive || tidx != m_statusTheme) {
        m_statusLive = live;
        m_statusTheme = tidx;
        const QString col = bbcolor::ensureContrast(live ? theme().busA : theme().mute,
                                                    theme().panel, bbcolor::kTextFloor)
                                .name(QColor::HexRgb);
        if (m_statusColour != col) {
            m_statusColour = col;
            m_status->setStyleSheet(QString("color:%1;").arg(col));
        }
    }

    if (++m_stateTicks >= 30) { m_stateTicks = 0; refreshCardStates(); }

    if (!m_strips.isEmpty()) {
        if (m_consoleChrome == 0 && m_central)
            m_consoleChrome = m_central->sizeHint().height() - (m_travel - bbui::travel());
        const int room = m_scroll ? m_scroll->viewport()->height() : height();
        const int want = m_consoleChrome == 0
            ? bbui::travel()
            : qBound(bbui::travel(),
                     bbui::travel() + room - m_consoleChrome,
                     bbui::travelMax());
        if (want != m_travel) {
            m_travel = want;
            for (auto* s : m_strips) s->setTravel(want);
            for (auto* b : m_buses)  b->setTravel(want);
            m_layoutDirty = true;
        }
        if (m_layoutDirty) {
            int top = 0;
            for (auto* w : m_strips) top = qMax(top, w->meterTop() - w->leadPad());
            for (auto* b : m_buses)  top = qMax(top, b->meterTop() - b->leadPad());
            for (auto* w : m_strips) w->setLeadPad(top - (w->meterTop() - w->leadPad()));
            for (auto* b : m_buses)  b->setLeadPad(top - (b->meterTop() - b->leadPad()));
            m_layoutDirty = false;
        }
    }
}
