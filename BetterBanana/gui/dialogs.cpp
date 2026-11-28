#include "dialogs.h"
#include "dialogbits.h"
#include "metrics.h"
#include "uihelpers.h"
#include "../common/streamsetup.h"
#include "../engine/autolevel.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace bb;

// ---------------------------------------------------------------------------
// VbanDialog
// ---------------------------------------------------------------------------
VbanDialog::VbanDialog(Shared* shm, QWidget* parent) : QDialog(parent), m_shm(shm)
{
    setWindowTitle("VBAN network streams");
    std::memset(m_out0, 0, sizeof(m_out0));
    std::memset(m_in0,  0, sizeof(m_in0));
    for (int t = 0; t < 16 && !vban_read(m_shm->vban, m_out0, m_in0); ++t) {}
    auto* root = new QVBoxLayout(this);
    bbdlg::chrome(root);
    root->addWidget(bbdlg::header("VBAN network streams",
        "Send a bus to another machine on the network, or receive one as a new input."));

    auto* outBox = new QGroupBox("OUTGOING  (a bus sent to a remote host)");
    auto* og = new QGridLayout(outBox);
    og->setSpacing(bbui::gapS() - 1);
    og->addWidget(makeLabel("ON", "caption"), 0, 0);
    og->addWidget(makeLabel("STREAM NAME", "caption"), 0, 1);
    og->addWidget(makeLabel("DESTINATION IP", "caption"), 0, 2);
    og->addWidget(makeLabel("PORT", "caption"), 0, 3);
    og->addWidget(makeLabel("SOURCE BUS", "caption"), 0, 4);
    for (int i = 0; i < kVbanStreams; ++i) {
        const VbanOutCfg& c = m_out0[i];
        m_out[i].on   = new QCheckBox;              m_out[i].on->setChecked(c.enabled != 0);
        m_out[i].name = new QLineEdit(c.name);      m_out[i].name->setMaximumWidth(bbui::px(130));
        m_out[i].host = new QLineEdit(c.host);      m_out[i].host->setMaximumWidth(bbui::px(130));
        m_out[i].host->setPlaceholderText("e.g. 192.168.1.20");
        m_out[i].port = new QSpinBox;               m_out[i].port->setRange(1, 65535);
        m_out[i].port->setValue(c.port ? c.port : 6980 + i);
        m_out[i].bus  = new QComboBox;
        for (int b = 0; b < kBuses; ++b) m_out[i].bus->addItem(kBusLabel[b]);
        m_out[i].bus->setCurrentIndex(qBound(0, c.source_bus, kBuses - 1));
        og->addWidget(m_out[i].on,   i + 1, 0);
        og->addWidget(m_out[i].name, i + 1, 1);
        og->addWidget(m_out[i].host, i + 1, 2);
        og->addWidget(m_out[i].port, i + 1, 3);
        og->addWidget(m_out[i].bus,  i + 1, 4);
    }
    root->addWidget(outBox);

    auto* inBox = new QGroupBox("INCOMING  (each becomes a selectable source)");
    auto* ig = new QGridLayout(inBox);
    ig->setSpacing(bbui::gapS() - 1);
    ig->addWidget(makeLabel("ON", "caption"), 0, 0);
    ig->addWidget(makeLabel("STREAM NAME", "caption"), 0, 1);
    ig->addWidget(makeLabel("PORT", "caption"), 0, 2);
    ig->addWidget(makeLabel("APPEARS AS", "caption"), 0, 3);
    for (int i = 0; i < kVbanStreams; ++i) {
        const VbanInCfg& c = m_in0[i];
        m_in[i].on   = new QCheckBox;           m_in[i].on->setChecked(c.enabled != 0);
        m_in[i].name = new QLineEdit(c.name);   m_in[i].name->setMaximumWidth(bbui::px(130));
        m_in[i].port = new QSpinBox;            m_in[i].port->setRange(1, 65535);
        m_in[i].port->setValue(c.port ? c.port : 6980 + i);
        ig->addWidget(m_in[i].on,   i + 1, 0);
        ig->addWidget(m_in[i].name, i + 1, 1);
        ig->addWidget(m_in[i].port, i + 1, 2);
        ig->addWidget(makeLabel(QString("bb_vban_in_%1").arg(i + 1), "caption", Qt::AlignLeft),
                      i + 1, 3);
    }
    root->addWidget(inBox);

    auto* okBtn     = new QPushButton("Apply and close");
    auto* cancelBtn = new QPushButton("Cancel");
    connect(okBtn,     &QPushButton::clicked, this, [this]{ apply(); accept(); });
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    root->addLayout(bbdlg::buttonRow(okBtn, cancelBtn));
    bbdlg::tameDefaults(this);
    bbdlg::rememberGeometry(this, "vban");
}

bool VbanDialog::revert()
{
    VbanOutCfg curOut[kVbanStreams] = {};
    VbanInCfg  curIn [kVbanStreams] = {};
    bool ok = false;
    for (int t = 0; t < 16 && !ok; ++t) ok = vban_read(m_shm->vban, curOut, curIn);

    bool changed = ok && (std::memcmp(curOut, m_out0, sizeof(m_out0)) != 0
                       || std::memcmp(curIn,  m_in0,  sizeof(m_in0))  != 0);
    if (!changed) return false;

    ShmWriteLock lk;
    seqlock_write_begin(m_shm->vban.seq);
    for (int i = 0; i < kVbanStreams; ++i) {
        m_shm->vban.out[i] = m_out0[i];
        m_shm->vban.in[i]  = m_in0[i];
    }
    seqlock_write_end(m_shm->vban.seq);
    return true;
}

void VbanDialog::reject()
{
    if (revert()) send_cmd(m_shm, kCmdVbanReload);
    QDialog::reject();
}

void VbanDialog::apply()
{
    ShmWriteLock lk;
    seqlock_write_begin(m_shm->vban.seq);
    for (int i = 0; i < kVbanStreams; ++i) {
        VbanOutCfg& c = m_shm->vban.out[i];
        c.enabled    = m_out[i].on->isChecked() ? 1 : 0;
        c.port       = m_out[i].port->value();
        c.source_bus = m_out[i].bus->currentIndex();
        c.channels   = 2; c.rate = 48000;
        std::snprintf(c.name, sizeof(c.name), "%s", m_out[i].name->text().toUtf8().constData());
        std::snprintf(c.host, sizeof(c.host), "%s", m_out[i].host->text().toUtf8().constData());
        VbanInCfg& n = m_shm->vban.in[i];
        n.enabled  = m_in[i].on->isChecked() ? 1 : 0;
        n.port     = m_in[i].port->value();
        n.channels = 2; n.rate = 48000;
        std::snprintf(n.name, sizeof(n.name), "%s", m_in[i].name->text().toUtf8().constData());
    }
    seqlock_write_end(m_shm->vban.seq);
}

// ---------------------------------------------------------------------------
// DuckDialog
// ---------------------------------------------------------------------------
DuckDialog::DuckDialog(Shared* shm, QWidget* parent) : QDialog(parent), m_shm(shm)
{
    setWindowTitle("Sidechain ducking");
    auto* root = new QVBoxLayout(this);
    bbdlg::chrome(root);
    root->addWidget(bbdlg::header("Sidechain ducking",
        "Strips marked KEY pull down every strip that has a depth set, so music "
        "gets out of the way while you talk."));

    auto* top = new QHBoxLayout;
    top->setSpacing(bbui::gapM());
    m_on = makeToggle("DUCKING ON", "eq", bbui::px(24));
    m_on->setChecked(m_shm->duck_enabled.load() != 0);
    connect(m_on, &QPushButton::toggled, this,
            [this](bool b) { m_shm->duck_enabled.store(b ? 1 : 0); });
    top->addWidget(m_on);

    auto addKnob = [&](const QString& cap, int lo, int hi, int val, double scale,
                       int decimals, const QString& suffix, std::function<void(int)> set) {
        auto* col = new QVBoxLayout;
        col->addWidget(makeLabel(cap, "caption"));
        auto* k = new Knob(lo, hi, val, false, suffix);
        k->setMinimumWidth(bbui::px(52));
        k->setScale(scale);
        k->setDecimals(decimals);
        k->setValue(val);
        QObject::connect(k, &Knob::valueChanged, this, std::move(set));
        col->addWidget(k, 0, Qt::AlignHCenter);
        top->addLayout(col);
    };
    addKnob("THRESHOLD", -800, 0, qRound(m_shm->duck_threshold_db.load() * 10.0f), 0.1, 1, " dB",
            [this](int v) { m_shm->duck_threshold_db.store(v / 10.0f); });
    addKnob("ATTACK", 1, 500, qRound(m_shm->duck_attack_ms.load()), 1.0, 0, " ms",
            [this](int v) { m_shm->duck_attack_ms.store(float(v)); });
    addKnob("RELEASE", 10, 5000, qRound(m_shm->duck_release_ms.load()), 1.0, 0, " ms",
            [this](int v) { m_shm->duck_release_ms.store(float(v)); });
    top->addStretch();
    m_env = makeLabel("idle", "value", Qt::AlignRight | Qt::AlignVCenter);
    m_env->setMinimumWidth(bbui::px(120));
    top->addWidget(m_env);
    root->addLayout(top);

    auto* grid = new QGridLayout;
    grid->setSpacing(bbui::gapS());
    grid->addWidget(makeLabel("STRIP", "caption", Qt::AlignLeft), 0, 0);
    grid->addWidget(makeLabel("KEY (triggers ducking)", "caption"), 0, 1);
    grid->addWidget(makeLabel("DEPTH (how far it drops)", "caption"), 0, 2);
    for (int i = 0; i < kStrips; ++i) {
        StripParams& p = m_shm->strip[i];
        grid->addWidget(makeLabel(labelFor(m_shm, true, i, kStripTitle[i]), "gain", Qt::AlignLeft), i + 1, 0);
        auto* key = makeToggle("KEY", "rec");
        key->setChecked(p.duck_key.load() != 0);
        connect(key, &QPushButton::toggled, this, [&p](bool b) { p.duck_key.store(b ? 1 : 0); });
        grid->addWidget(key, i + 1, 1);
        auto* depth = new Knob(-600, 0, 0, false, " dB");
        depth->setMinimumWidth(bbui::px(52));
        depth->setValue(qRound(p.duck_depth_db.load() * 10.0f));
        connect(depth, &Knob::valueChanged, this, [&p](int v) { p.duck_depth_db.store(v / 10.0f); });
        grid->addWidget(depth, i + 1, 2, Qt::AlignHCenter);
    }
    root->addLayout(grid);

    auto* btns = new QHBoxLayout;
    btns->addStretch();
    auto* close = new QPushButton("Close");
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    btns->addWidget(close);
    root->addLayout(btns);

    resize(560, 400);
    bbdlg::rememberGeometry(this, "duck");
    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &DuckDialog::refresh);
    m_timer->start(60);
}

void DuckDialog::showEvent(QShowEvent* e)
{
    QDialog::showEvent(e);
    if (m_timer && !m_timer->isActive()) m_timer->start(60);
    refresh();
}

void DuckDialog::hideEvent(QHideEvent* e)
{
    if (m_timer) m_timer->stop();
    QDialog::hideEvent(e);
}

void DuckDialog::refresh()
{
    const float e = m_shm->meters.duck_env.load(std::memory_order_relaxed);
    m_env->setText(e < 0.02f ? "idle" : QString::asprintf("ducking  %.0f%%", e * 100.0));
}

// ---------------------------------------------------------------------------
// StreamDialog
// ---------------------------------------------------------------------------
StreamDialog::StreamDialog(Shared* shm, QWidget* parent) : QDialog(parent), m_shm(shm)
{
    setWindowTitle("Discord stream");
    auto* root = new QVBoxLayout(this);
    bbdlg::chrome(root);
    root->addWidget(bbdlg::header("Discord stream",
        "What the people watching your screen share hear. One bus feeds the stream, and "
        "the engine keeps Discord's capture on that bus alone: callers never hear "
        "themselves, and nothing reaches the viewers twice."));

    auto* grid = new QGridLayout;
    grid->setSpacing(bbui::gapS());
    auto row = [&](int r, const QString& cap, QLabel*& val) {
        grid->addWidget(makeLabel(cap, "caption", Qt::AlignLeft | Qt::AlignTop), r, 0);
        val = makeLabel("-", "value", Qt::AlignLeft | Qt::AlignTop);
        val->setWordWrap(true);
        grid->addWidget(val, r, 1);
    };
    row(0, "STREAM BUS", m_bus);
    row(1, "SINK", m_sink);
    row(2, "DISCORD", m_discord);
    grid->setColumnStretch(1, 1);
    root->addLayout(grid);

    m_warn = makeLabel("", "alert", Qt::AlignLeft);
    m_warn->setWordWrap(true);
    m_warn->hide();
    root->addWidget(m_warn);

    root->addSpacing(bbui::gapS());
    root->addWidget(makeLabel("SET UP", "caption", Qt::AlignLeft));
    m_plan = makeLabel("", "gain", Qt::AlignLeft);
    m_plan->setWordWrap(true);
    root->addWidget(m_plan);
    {
        auto* r = new QHBoxLayout;
        m_setupAl = new QCheckBox("Also switch on auto-level");
        m_setup = new QPushButton("Set up");
        m_setup->setToolTip("Picks the stream bus, routes your app audio to it, keeps your "
                            "microphone and your callers off it, and gives every strip a "
                            "STREAM send. Shown above before anything changes.");
        connect(m_setup, &QPushButton::clicked, this, &StreamDialog::runSetup);
        connect(m_setupAl, &QCheckBox::toggled, this, &StreamDialog::refresh);
        r->addWidget(m_setupAl);
        r->addStretch();
        r->addWidget(m_setup);
        root->addLayout(r);
    }

    root->addSpacing(bbui::gapS());
    root->addWidget(makeLabel("THE STREAM BUS", "caption", Qt::AlignLeft));
    m_pre = new QCheckBox("Pre-fader: each strip reaches the stream at its STREAM send, "
                          "not its fader");
    m_pre->setToolTip("Then the faders set what you hear and the STREAM knobs what viewers "
                      "hear. Switching on starts every send at its fader, so nothing jumps.");
    connect(m_pre, &QCheckBox::toggled, this, [this](bool on) {
        const int sb = m_shm->stream.bus.load();
        if (sb >= 0 && sb < kPhysBuses) set_prefader(m_shm, sb, on);
    });
    root->addWidget(m_pre);
    {
        auto* r = new QHBoxLayout;
        r->setSpacing(bbui::gapM());
        m_al = new QCheckBox("Auto-level: keep the stream at a steady loudness");
        m_al->setToolTip("Rides the stream slowly toward the target, whatever your apps are set "
                         "to. It never lifts silence or hiss, and holds while the ducker works.");
        connect(m_al, &QCheckBox::toggled, this, [this](bool on) {
            const int sb = m_shm->stream.bus.load();
            if (sb >= 0 && sb < kPhysBuses) m_shm->bus[sb].al_on.store(on ? 1 : 0);
        });
        r->addWidget(m_al, 1);
        auto* col = new QVBoxLayout;
        col->addWidget(makeLabel("TARGET", "caption"));
        m_alTarget = new Knob(int(kAlTargetMin * 10), int(kAlTargetMax * 10),
                              int(kAlDefaultTarget * 10), false, " LUFS");
        m_alTarget->setMinimumWidth(bbui::px(52));
        connect(m_alTarget, &Knob::valueChanged, this, [this](int v) {
            const int sb = m_shm->stream.bus.load();
            if (sb >= 0 && sb < kPhysBuses) m_shm->bus[sb].al_target.store(v / 10.0f);
        });
        col->addWidget(m_alTarget, 0, Qt::AlignHCenter);
        r->addLayout(col);
        m_alNow = makeLabel("", "gain", Qt::AlignRight | Qt::AlignVCenter);
        m_alNow->setMinimumWidth(bbui::px(150));
        r->addWidget(m_alNow);
        root->addLayout(r);
    }
    {
        auto* r = new QHBoxLayout;
        r->addWidget(makeLabel("Let into Discord's capture:", "caption", Qt::AlignLeft));
        m_guard = new QComboBox;
        m_guard->addItem("the stream bus only (recommended)", int(kGuardModeOn));
        m_guard->addItem("anything but your callers", int(kGuardModeEcho));
        m_guard->addItem("anything - leave Discord alone", int(kGuardModeOff));
        connect(m_guard, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0) m_shm->stream_guard_mode.store(m_guard->itemData(i).toInt());
        });
        r->addWidget(m_guard, 1);
        root->addLayout(r);
    }

    root->addStretch();
    root->addWidget(makeLabel("Changes apply at once. Save a preset (Ctrl+S) to keep them.",
                              "caption", Qt::AlignLeft));
    auto* close = new QPushButton("Close");
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    root->addLayout(bbdlg::buttonRow(nullptr, close));

    resize(600, 520);
    bbdlg::rememberGeometry(this, "stream");
    bbdlg::tameDefaults(this);
    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &StreamDialog::refresh);
    m_timer->start(250);
    refresh();
}

void StreamDialog::showEvent(QShowEvent* e)
{
    QDialog::showEvent(e);
    if (m_timer && !m_timer->isActive()) m_timer->start(250);
    refresh();
}

void StreamDialog::hideEvent(QHideEvent* e)
{
    if (m_timer) m_timer->stop();
    QDialog::hideEvent(e);
}

void StreamDialog::refresh()
{
    const int sb = m_shm->stream.bus.load(std::memory_order_relaxed);
    const bool have = sb >= 0 && sb < kPhysBuses;
    auto set = [](QLabel* l, const QString& t) { if (l->text() != t) l->setText(t); };

    set(m_bus, have ? QString("%1  (%2)").arg(kBusLabel[sb], labelFor(m_shm, false, sb, kBusLabel[sb]))
                    : QString("none yet - Set up picks one"));

    static const char* const sink[] = {
        "not there yet", "being created", "ready",
        "ready (made by an old config file; the engine takes over after your next login)",
        "could not be created - retrying" };
    set(m_sink, sink[std::clamp(m_shm->stream.sink_state.load(), 0, 4)]);

    const int st = m_shm->stream.guard_state.load();
    static const char* const guard[] = {
        "the guard is off - Discord captures whatever it likes",
        "not sharing your screen right now",
        "sharing - your callers are kept out (no stream bus set up)",
        "sharing - the stream bus goes to Discord, once, and nothing else",
        "sharing a window - the stream bus goes into every capture",
        "sharing - but the stream bus is not running" };
    QString d = guard[std::clamp(st, 0, 5)];
    if (st >= kGuardEchoOnly)
        d += QString("\n%1 capture stream%2 \u00B7 %3 link%4 made \u00B7 %5 removed")
                 .arg(m_shm->stream.captures.load()).arg(m_shm->stream.captures.load() == 1 ? "" : "s")
                 .arg(m_shm->stream.links_made.load()).arg(m_shm->stream.links_made.load() == 1 ? "" : "s")
                 .arg(m_shm->stream.echo_dropped.load() + m_shm->stream.dup_dropped.load());
    set(m_discord, d);

    const bool fallback = st == kGuardFallback;
    if (fallback)
        set(m_warn, "Discord is sharing a single window, so it is not capturing the stream bus "
                    "by itself. It still works, but share your Entire Screen for the cleanest "
                    "result.");
    m_warn->setVisible(fallback);

    StreamSetupOpts o;
    o.autolevel = m_setupAl->isChecked();
    const StreamSetupPlan plan = plan_stream_setup(m_shm, o);
    QString pt;
    if (!plan.ok) pt = QString::fromStdString(plan.error);
    else if (plan.actions.empty()) pt = "Everything is set up.";
    else {
        pt = "Set up will:";
        for (const auto& a : plan.actions) pt += "\n  \u2022 " + QString::fromStdString(a.what);
    }
    set(m_plan, pt);
    m_setup->setEnabled(plan.ok && !plan.actions.empty());

    {
        QSignalBlocker b1(m_pre), b2(m_al), b3(m_guard);
        m_pre->setEnabled(have);
        m_al->setEnabled(have);
        m_alTarget->setEnabled(have);
        m_pre->setChecked(have && m_shm->bus[sb].prefader.load());
        m_al->setChecked(have && m_shm->bus[sb].al_on.load());
        const int gi = m_guard->findData(m_shm->stream_guard_mode.load());
        if (gi >= 0) m_guard->setCurrentIndex(gi);
    }
    if (have && !m_alTarget->isDragging()) {
        const int tv = int(std::lround(m_shm->bus[sb].al_target.load() * 10.0f));
        if (m_alTarget->value() != tv) {
            QSignalBlocker bt(m_alTarget);
            m_alTarget->setValue(tv);
        }
    }

    QString now;
    if (have && m_shm->bus[sb].al_on.load()) {
        static const char* const as[] = { "off", "tracking", "holding: too quiet to judge",
                                          "holding: ducker active", "at its limit" };
        now = QString::asprintf("%+.1f dB  ", m_shm->meters.bus_al_db[sb].load())
            + as[std::clamp(m_shm->meters.bus_al_state[sb].load(), 0, 4)];
    }
    if (have) {
        const float l = m_shm->meters.bus_lufs_s[sb].load();
        now += (now.isEmpty() ? "" : "\n")
             + (l <= -70.0f ? QString("silent") : QString::asprintf("%.1f LUFS now", l));
    }
    set(m_alNow, now);
}

void StreamDialog::runSetup()
{
    StreamSetupOpts o;
    o.autolevel = m_setupAl->isChecked();
    const StreamSetupPlan plan = plan_stream_setup(m_shm, o);
    if (plan.ok) apply_stream_setup(m_shm, plan);
    refresh();
}

// ---------------------------------------------------------------------------
// AppsDialog
// ---------------------------------------------------------------------------
AppsDialog::AppsDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Applications");
    auto* root = new QVBoxLayout(this);
    bbdlg::chrome(root);
    root->addWidget(bbdlg::header("Applications",
        "Where each program's audio goes. A choice made here is remembered and "
        "re-applied the next time that program starts."));

    auto* playBox = new QGroupBox("PLAYING  (send an app into a BetterBanana strip)");
    m_playLay = new QVBoxLayout(playBox);
    m_playEmpty = makeLabel("nothing playing", "caption", Qt::AlignLeft);
    m_playLay->addWidget(m_playEmpty);
    root->addWidget(playBox);

    auto* capBox = new QGroupBox("RECORDING  (point an app at a BetterBanana bus)");
    m_capLay = new QVBoxLayout(capBox);
    m_capEmpty = makeLabel("nothing recording", "caption", Qt::AlignLeft);
    m_capLay->addWidget(m_capEmpty);
    root->addWidget(capBox);

    auto* memBox = new QGroupBox("REMEMBERED  (not playing now; applied when they next start)");
    m_memLay = new QVBoxLayout(memBox);
    m_memEmpty = makeLabel("no saved application rules yet", "caption", Qt::AlignLeft);
    m_memLay->addWidget(m_memEmpty);
    root->addWidget(memBox);

    root->addWidget(makeLabel(
        "Pick a target and it is remembered; the app is re-routed automatically "
        "whenever it starts playing again.", "caption", Qt::AlignLeft));

    auto* btns = new QHBoxLayout;
    btns->addStretch();
    auto* close = new QPushButton("Close");
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    btns->addWidget(close);
    root->addLayout(btns);

    resize(620, 460);
    bbdlg::rememberGeometry(this, "apps");
    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &AppsDialog::refresh);
}

void AppsDialog::showEvent(QShowEvent* e)
{
    QDialog::showEvent(e);
    if (m_timer && !m_timer->isActive()) m_timer->start(1000);
    refresh();
}

void AppsDialog::hideEvent(QHideEvent* e)
{
    if (m_timer) m_timer->stop();
    QDialog::hideEvent(e);
}

void AppsDialog::closeEvent(QCloseEvent* e)
{
    if (m_timer) m_timer->stop();
    QDialog::closeEvent(e);
}

void AppsDialog::rebuild(bool playback, const QVector<StreamInfo>& streams,
                         const QStringList& devIds, const QStringList& devLabels)
{
    QVBoxLayout* lay = playback ? m_playLay : m_capLay;

    for (int i = m_rows.size() - 1; i >= 0; --i) {
        if (m_rows[i].playback != playback) continue;
        bool found = false;
        for (const auto& s : streams) if (s.index == m_rows[i].index) { found = true; break; }
        if (!found) { delete m_rows[i].holder; m_rows.remove(i); }
    }

    for (const StreamInfo& s : streams) {
        Row* row = nullptr;
        for (auto& r : m_rows) if (r.playback == playback && r.index == s.index) { row = &r; break; }

        if (!row) {
            Row nr;
            nr.index = s.index;
            nr.playback = playback;
            nr.app = s.app;
            nr.holder = new QWidget;
            auto* h = new QHBoxLayout(nr.holder);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(bbui::px(8));
            nr.name = makeLabel(s.label, "gain", Qt::AlignLeft);
            nr.name->setMinimumWidth(bbui::px(200));
            nr.target = new QComboBox;
            nr.target->setMinimumWidth(bbui::px(230));
            const int idx = nr.index;
            const bool pb = playback;
            const QString app = s.app;
            QComboBox* combo = nr.target;
            connect(combo, &QComboBox::activated, this, [this, combo, idx, pb, app](int) {
                const QString id = combo->currentData().toString();
                if (id.isEmpty()) return;
                pactlAsync({ pb ? "move-sink-input" : "move-source-output",
                             QString::number(idx), id }, this, [](const QString&) {});
                setRule(app, pb, id);
            });
            nr.forget = new QPushButton("Forget");
            nr.forget->setFixedWidth(bbui::px(64));
            nr.forget->hide();
            connect(nr.forget, &QPushButton::clicked, this, [this, app, pb] {
                setRule(app, pb, QString());
                m_memShown.clear();
                refresh();
            });
            h->addWidget(nr.name, 0, Qt::AlignVCenter);
            h->addWidget(nr.target, 1, Qt::AlignVCenter);
            h->addWidget(nr.forget, 0, Qt::AlignVCenter);
            lay->addWidget(nr.holder);
            m_rows.append(nr);
            row = &m_rows.last();
        }

        row->name->setText(s.label);
        const QString rule = ruleFor(row->app, playback);
        row->forget->setVisible(!rule.isEmpty());
        row->forget->setToolTip(rule.isEmpty()
            ? QString()
            : QString("Auto-routed to %1 whenever it starts.\nClick to forget the rule.").arg(rule));

        const QString extra = devIds.contains(s.target)
            ? QString()
            : (s.target.isEmpty() ? QStringLiteral("- not routed by BetterBanana -")
                                  : s.target + "  (not selectable here)");
        const int wantCount = devIds.size() + (extra.isEmpty() ? 0 : 1);
        if (!row->target->view()->isVisible()
            && (row->target->count() != wantCount || row->extra != extra)) {
            QSignalBlocker blk(row->target);
            row->extra = extra;
            row->target->clear();
            if (!extra.isEmpty()) row->target->addItem(extra, QString());
            for (int i = 0; i < devIds.size(); ++i)
                row->target->addItem(devLabels.value(i), devIds.at(i));
        }
        if (!row->target->view()->isVisible()) {
            const int want = extra.isEmpty() ? row->target->findData(s.target) : 0;
            if (want >= 0 && want != row->target->currentIndex()) {
                QSignalBlocker blk(row->target);
                row->target->setCurrentIndex(want);
            }
        }
    }

    (playback ? m_playEmpty : m_capEmpty)->setVisible(streams.isEmpty());
}

void AppsDialog::rebuildRemembered(const QVector<StreamInfo>& playStreams,
                                   const QVector<StreamInfo>& capStreams)
{
    QStringList live;
    for (const StreamInfo& s : playStreams) live << s.app;
    for (const StreamInfo& s : capStreams)  live << s.app;

    QStringList want;
    for (const auto& r : allRules()) if (!live.contains(r.first)) want << r.first;
    want.sort();
    if (want == m_memShown) return;
    m_memShown = want;

    qDeleteAll(m_memRows);
    m_memRows.clear();
    for (const auto& r : allRules()) {
        if (live.contains(r.first)) continue;
        auto* holder = new QWidget;
        auto* h = new QHBoxLayout(holder);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(bbui::px(8));
        auto* nm = makeLabel(r.first + (r.second ? "" : "  (mic)"), "caption", Qt::AlignLeft);
        nm->setMinimumWidth(bbui::px(200));
        auto* tgt = makeLabel(ruleFor(r.first, r.second), "gain", Qt::AlignLeft);
        auto* forget = new QPushButton("Forget");
        forget->setFixedWidth(bbui::px(64));
        const QString app = r.first;
        const bool pb = r.second;
        connect(forget, &QPushButton::clicked, this, [this, app, pb] {
            setRule(app, pb, QString());
            m_memShown.clear();
            rebuildRemembered(m_lastPlay, m_lastCap);
        });
        h->addWidget(nm, 0, Qt::AlignVCenter);
        h->addWidget(tgt, 1, Qt::AlignVCenter);
        h->addWidget(forget, 0, Qt::AlignVCenter);
        m_memLay->addWidget(holder);
        m_memRows.append(holder);
    }
    m_memEmpty->setVisible(m_memRows.isEmpty());
}

void AppsDialog::refresh()
{
    if (m_refreshBusy) return;
    m_refreshBusy = true;

    struct Fetch {
        QString sinksJson, sourcesJson, sinkInJson, sinkShort, sourceOutJson, srcShort;
        int pending = 6;
    };
    auto acc = std::make_shared<Fetch>();
    const uint32_t round = ++m_refreshRound;

    auto done = [this, acc, round]() {
        if (--acc->pending > 0) return;
        if (round != m_refreshRound) return;
        m_refreshBusy = false;

        if (!acc->sinksJson.isEmpty() && !acc->sinkInJson.isEmpty() && !acc->sinkShort.isEmpty()) {
            QStringList sinkIds, sinkLabels;
            parseTargets(acc->sinksJson, true, sinkIds, sinkLabels);
            m_lastPlay = parseStreams(acc->sinkInJson, acc->sinkShort, true);
            rebuild(true, m_lastPlay, sinkIds, sinkLabels);
        }
        if (!acc->sourcesJson.isEmpty() && !acc->sourceOutJson.isEmpty() && !acc->srcShort.isEmpty()) {
            QStringList srcIds, srcLabels;
            parseTargets(acc->sourcesJson, false, srcIds, srcLabels);
            m_lastCap = parseStreams(acc->sourceOutJson, acc->srcShort, false);
            rebuild(false, m_lastCap, srcIds, srcLabels);
        }
        rebuildRemembered(m_lastPlay, m_lastCap);
    };

    pactlAsync({ "-f", "json", "list", "sinks" }, this, [acc, done](const QString& o) { acc->sinksJson = o; done(); });
    pactlAsync({ "-f", "json", "list", "sources" }, this, [acc, done](const QString& o) { acc->sourcesJson = o; done(); });
    pactlAsync({ "-f", "json", "list", "sink-inputs" }, this, [acc, done](const QString& o) { acc->sinkInJson = o; done(); });
    pactlAsync({ "list", "short", "sinks" }, this, [acc, done](const QString& o) { acc->sinkShort = o; done(); });
    pactlAsync({ "-f", "json", "list", "source-outputs" }, this, [acc, done](const QString& o) { acc->sourceOutJson = o; done(); });
    pactlAsync({ "list", "short", "sources" }, this, [acc, done](const QString& o) { acc->srcShort = o; done(); });
}
