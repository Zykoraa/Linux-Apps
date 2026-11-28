#include "diagnosedialog.h"
#include "dialogbits.h"
#include "metrics.h"
#include "pactl.h"
#include "uihelpers.h"
#include "../engine/delay.h"

#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

using namespace bb;

namespace {

struct Finding {
    int     level = 0;                  // 0 problem, 1 warning, 2 note
    QString title;
    QString detail;
    QString fixLabel;                   // empty: nothing to press
    std::function<void()> fix;
};

struct DiagSnapshot {
    QString shortSinks;
    QString shortSources;
    QString sinkInputsJson;
    QString defaultSink;
    QString defaultSource;
};

static QVector<Finding> diagnose(Shared* shm, const DiagSnapshot& snap,
                                 const std::function<void()>& onRestart,
                                 DiagnoseDialog* asyncCtx)
{
    QVector<Finding> f;
    if (!shm || !shm_compatible(shm)) return f;

    auto sname = [shm](int i) { return labelFor(shm, true,  i, kStripTitle[i]); };
    auto bname = [shm](int b) { return labelFor(shm, false, b, kBusLabel[b]); };

    char hw[kHwStrips][kNameLen] = {}, bo[kPhysBuses][kNameLen] = {};
    uint32_t seq = 0;
    bool routed = false;
    for (int t = 0; t < 16 && !routed; ++t) routed = routing_read(shm->routing, seq, hw, bo);

    QSet<QString> present;
    for (const QString& ln : (snap.shortSinks + "\n" + snap.shortSources)
                                 .split('\n', Qt::SkipEmptyParts)) {
        const QStringList c = ln.split('\t');
        if (c.size() >= 2) present.insert(c.at(1));
    }

    QStringList gone;
    for (const char* n : { "bb_vaio", "bb_aux", "bb_cable1", "bb_b1", "bb_b2" })
        if (!present.contains(QString(n))) gone << n;
    if (!gone.isEmpty())
        f.append({ 0, "The engine's virtual devices are missing from the graph",
                   QString("%1 %2 not in PipeWire's device list. The engine can be "
                           "running - same pid, heartbeat ticking, unit active - with "
                           "every one of its nodes gone, which is what a PipeWire "
                           "restart does to it. No audio moves at all in that state.")
                       .arg(gone.join(", "), gone.size() == 1 ? "is" : "are"),
                   "Restart the engine", onRestart });

    for (int i = 0; i < kStrips && routed; ++i) {
        if (shm->strip[i].mute.load()) continue;
        if (i < kHwStrips && !hw[i][0]) continue;
        for (int b = 0; b < kPhysBuses; ++b) {
            if (!shm->strip[i].bus_on[b].load() || bo[b][0]) continue;
            f.append({ 0, QString("%1 feeds %2, which has no output device")
                              .arg(sname(i), bname(b)),
                       QString("An A bus with no device assigned publishes no node, so "
                               "everything routed into it is discarded without a word. "
                               "Either give %1 an output device, or turn its button off "
                               "on %2.").arg(bname(b), sname(i)), {}, {} });
        }
    }

    for (int i = 0; i < kHwStrips && routed; ++i) {
        const QString dev = QString::fromUtf8(hw[i]);
        if (dev.isEmpty() || dev.startsWith(kCablePrefix)) continue;
        if (shm->strip[i].present.load()) continue;
        f.append({ 0, QString("%1 is set to a device that is not connected").arg(sname(i)),
                   QString("The strip is assigned to \"%1\", which PipeWire is not "
                           "offering. It stays silent until that device comes back.")
                       .arg(dev), {}, {} });
    }
    for (int b = 0; b < kPhysBuses && routed; ++b) {
        const QString dev = QString::fromUtf8(bo[b]);
        if (dev.isEmpty() || present.contains(dev)) continue;
        f.append({ 0, QString("%1 is set to a device that is not connected").arg(bname(b)),
                   QString("The bus is assigned to \"%1\", which PipeWire is not "
                           "offering, so everything routed into it goes nowhere.")
                       .arg(dev), {}, {} });
    }

    if (routed) {
        float lat[kPhysBuses], del[kPhysBuses], want[kPhysBuses];
        bool  inc[kPhysBuses];
        for (int b = 0; b < kPhysBuses; ++b) {
            lat[b] = shm->out_latency_ms[b].load();
            del[b] = shm->bus[b].delay_ms.load();
            inc[b] = bo[b][0] && std::strcmp(bo[b], kStreamSinkName) != 0;
        }
        const float ex = excess_delay_ms(lat, del, kPhysBuses, inc, want);
        int worst = -1;
        for (int b = 0; b < kPhysBuses; ++b) {
            if (!inc[b] || lat[b] < 0.0f) continue;
            if (worst < 0 || del[b] - want[b] > del[worst] - want[worst]) worst = b;
        }
        if (ex >= 50.0f && worst >= 0)
            f.append({ 0, QString("%1 is held back %2 ms more than anything needs")
                              .arg(bname(worst)).arg(ex, 0, 'f', 0),
                       QString("Time alignment holds an output back so it meets the "
                               "slowest device you are listening on. Unplug that device "
                               "- swapping Bluetooth earbuds for wired headphones does "
                               "it - and the padding stays behind with nothing left to "
                               "justify it. Everything through %1 arrives %2 ms late, "
                               "and no meter or setting shows it.")
                           .arg(bname(worst)).arg(ex, 0, 'f', 0),
                       "Clear the output delays",
                       [shm] {
                           if (!shm || !shm_compatible(shm)) return;
                           for (int b = 0; b < kPhysBuses; ++b)
                               shm->bus[b].delay_ms.store(0.0f);
                       } });
    }

    int streamBus = -1;
    for (int b = 0; b < kPhysBuses && routed; ++b)
        if (QString::fromUtf8(bo[b]) == QString(kStreamSinkName)) streamBus = b;
    if (streamBus >= 0 && shm->strip[kAuxStrip].bus_on[streamBus].load())
        f.append({ 0, QString("%1 is routed to the stream bus, so callers hear themselves")
                          .arg(sname(kAuxStrip)),
                   QString("%1 is where incoming voice arrives. Sending it to %2, which "
                           "is what a screen share transmits, mixes everyone's own voice "
                           "back into the stream as an echo - and the people hearing it "
                           "are the only ones who can tell.")
                       .arg(sname(kAuxStrip), bname(streamBus)),
                   "Turn that route off",
                   [shm, streamBus] {
                       if (!shm || !shm_compatible(shm)) return;
                       shm->strip[kAuxStrip].bus_on[streamBus].store(0);
                   } });

    if (shm->duck_enabled.load()) {
        int key = -1;
        for (int i = 0; i < kStrips; ++i)
            if (shm->strip[i].duck_key.load()) { key = i; break; }
        bool depth = false;
        for (int i = 0; i < kStrips; ++i)
            depth = depth || shm->strip[i].duck_depth_db.load() < -0.05f;
        const float thr = shm->duck_threshold_db.load();

        if (key < 0)
            f.append({ 1, "Ducking is on, but no strip is set as the key",
                       "Nothing triggers it, so it never does anything. Mark the strip "
                       "that should cause the ducking - usually the microphone.", {}, {} });
        else if (!depth)
            f.append({ 1, "Ducking is on, but no strip has a depth",
                       "Something triggers it and nothing responds. Give the strips that "
                       "should get out of the way a depth in dB.", {}, {} });

        if (key >= 0 && thr <= -60.0f)
            f.append({ 1, "The ducking threshold is at the bottom of its range",
                       QString("At %1 dB almost anything on %2 - a fan, a keyboard, your "
                               "own speakers bleeding into the microphone - holds the "
                               "ducker permanently open, so the strips it controls never "
                               "come back up. A speaking voice usually sits near -20 dB.")
                           .arg(thr, 0, 'f', 1).arg(sname(key)), {}, {} });

        if (key >= 0 && shm->meters.duck_env.load() > 0.7f) {
            const float lin = qMax(shm->meters.strip_pre[key][0].load(),
                                   shm->meters.strip_pre[key][1].load());
            const float db = lin > 1e-6f ? 20.0f * std::log10(lin) : -99.9f;
            f.append({ 1, "The ducker is holding strips down right now",
                       QString("%1 is at %2 dB against a %3 dB threshold. If nobody is "
                               "talking, the threshold is below the room and the ducked "
                               "strips will never come back up.")
                           .arg(sname(key)).arg(db, 0, 'f', 1).arg(thr, 0, 'f', 1),
                       {}, {} });
        }
    }

    for (const StreamInfo& si : parseStreams(snap.sinkInputsJson, snap.shortSinks, true)) {
        if (si.wanted.isEmpty() || si.target.isEmpty() || si.wanted == si.target) continue;
        bool numeric = false;
        si.wanted.toLongLong(&numeric);
        if (numeric) continue;
        if (!present.contains(si.wanted)) continue;
        f.append({ 0, QString("%1 is not playing where it asked to").arg(si.app),
                   QString("It requested \"%1\" and PipeWire put it on \"%2\". That is "
                           "WirePlumber replaying a saved choice from "
                           "~/.local/state/wireplumber, and it wins over the setting "
                           "inside the application - changing it there will not stick. "
                           "Moving the stream now is what makes WirePlumber save the new "
                           "answer instead.").arg(si.wanted, si.target),
                   QString("Move it to %1").arg(si.wanted),
                   [si, asyncCtx] {
                       pactlAsync({ "move-sink-input", QString::number(si.index), si.wanted },
                                  asyncCtx, [](const QString&) {});
                   } });
    }

    const double load = shm->dsp_load.load() / 10.0;
    if (load > 70.0)
        f.append({ 1, QString("The mixer is using %1% of its realtime budget")
                          .arg(load, 0, 'f', 1),
                   "Past about 80% the audio starts breaking up. Formant shifting is the "
                   "most expensive thing here; turning it off on a strip that is not "
                   "using it buys back the most.", {}, {} });

    for (int i = 0; i < kStrips; ++i)
        if (shm->strip[i].solo.load())
            f.append({ 2, QString("%1 is soloed").arg(sname(i)),
                       "Every other input is silenced on the buses this strip feeds. It "
                       "is easy to leave up, and it sounds exactly like the other strips "
                       "having stopped working.",
                       "Clear it",
                       [shm, i] {
                           if (shm && shm_compatible(shm)) shm->strip[i].solo.store(0);
                       } });

    for (int b = 0; b < kPhysBuses && routed; ++b)
        if (bo[b][0] && shm->bus[b].mute.load())
            f.append({ 2, QString("%1 is muted").arg(bname(b)),
                       QString("It has \"%1\" assigned, so something is routed there and "
                               "nothing is coming out.").arg(QString::fromUtf8(bo[b])),
                       "Unmute it",
                       [shm, b] {
                           if (shm && shm_compatible(shm)) shm->bus[b].mute.store(0);
                       } });

    const QString defSink = snap.defaultSink.trimmed();
    const QString defSrc  = snap.defaultSource.trimmed();
    if (!defSink.isEmpty() && !defSink.startsWith("bb_") && present.contains("bb_vaio"))
        f.append({ 1, "The system's default output is not a BetterBanana device",
                   QString("New applications will open on \"%1\" and never appear on a "
                           "strip. A PipeWire restart resets this, and it is the usual "
                           "reason everything sounds fine while the mixer shows nothing.")
                       .arg(defSink),
                   "Point it at VAIO",
                   [asyncCtx] { pactlAsync({ "set-default-sink", "bb_vaio" }, asyncCtx, [](const QString&) {}); } });
    if (!defSrc.isEmpty() && !defSrc.startsWith("bb_") && present.contains("bb_b1"))
        f.append({ 1, "The system's default input is not a BetterBanana device",
                   QString("Applications that record will open on \"%1\" rather than on "
                           "what the mixer sends out of B1.").arg(defSrc),
                   "Point it at B1",
                   [asyncCtx] { pactlAsync({ "set-default-source", "bb_b1" }, asyncCtx, [](const QString&) {}); } });

    std::stable_sort(f.begin(), f.end(),
                     [](const Finding& a, const Finding& b) { return a.level < b.level; });
    return f;
}

} // namespace

DiagnoseDialog::DiagnoseDialog(Shared* shm, std::function<void()> onRestartEngine, QWidget* parent)
    : QDialog(parent), m_shm(shm), m_onRestart(std::move(onRestartEngine))
{
    setWindowTitle("Check this setup");
    auto* root = new QVBoxLayout(this);
    bbdlg::chrome(root);
    root->addWidget(bbdlg::header("Check this setup",
        "Things that are wrong without looking wrong"));

    m_summary = new QLabel;
    m_summary->setWordWrap(true);
    root->addWidget(m_summary);

    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto* holder = new QWidget;
    m_list = new QVBoxLayout(holder);
    m_list->setContentsMargins(0, 0, 0, 0);
    m_list->setSpacing(bbui::gapS());
    m_list->addStretch(1);
    area->setWidget(holder);
    root->addWidget(area, 1);

    auto* again = new QPushButton("Check again");
    connect(again, &QPushButton::clicked, this, &DiagnoseDialog::recheck);
    auto* close = new QPushButton("Close");
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    root->addLayout(bbdlg::buttonRow(close, again));
    bbdlg::rememberGeometry(this, "diagnose");
    bbdlg::tameDefaults(this);
    resize(qMax(width(), bbui::px(660)), qMax(height(), bbui::px(480)));
    recheck();
}

void DiagnoseDialog::recheck()
{
    while (m_list->count() > 1) {
        QLayoutItem* it = m_list->takeAt(0);
        if (QWidget* w = it->widget()) w->deleteLater();
        delete it;
    }
    if (!m_shm || !shm_compatible(m_shm)) {
        m_summary->setText("Audio engine shared state is incompatible.");
        return;
    }

    m_summary->setText("Checking setup...");

    auto snap = std::make_shared<DiagSnapshot>();
    auto pending = std::make_shared<int>(5);
    const uint32_t round = ++m_checkRound;

    auto finish = [this, snap, pending, round]() {
        if (--(*pending) > 0) return;
        if (round != m_checkRound) return;

        while (m_list->count() > 1) {
            QLayoutItem* it = m_list->takeAt(0);
            if (QWidget* w = it->widget()) w->deleteLater();
            delete it;
        }

        const QVector<Finding> found = diagnose(m_shm, *snap, m_onRestart, this);
        int problems = 0, warnings = 0;
        for (const Finding& f : found) { if (f.level == 0) ++problems; else if (f.level == 1) ++warnings; }

        if (found.isEmpty())
            m_summary->setText("Nothing to report. Every check below the surface passed: the "
                               "engine's devices are in the graph, everything routed has "
                               "somewhere to go, and no application has been overruled.");
        else
            m_summary->setText(QString("%1 to fix, %2 worth a look, %3 worth knowing.")
                                   .arg(problems).arg(warnings)
                                   .arg(found.size() - problems - warnings));

        static const char* kChipRole[] = { "mute", "solo", "accent" };
        static const char* kChipText[] = { "FIX",  "LOOK", "NOTE" };
        for (const Finding& f : found) {
            auto* card = new QWidget;
            card->setProperty("role", "card");
            auto* lay = new QGridLayout(card);
            lay->setContentsMargins(bbui::gapM(), bbui::gapS(), bbui::gapM(), bbui::gapS());
            lay->setHorizontalSpacing(bbui::gapM());

            auto* chip = new QLabel(kChipText[f.level]);
            chip->setProperty("role", "diagchip");
            chip->setProperty("sev", kChipRole[f.level]);
            chip->setAlignment(Qt::AlignCenter);
            lay->addWidget(chip, 0, 0, Qt::AlignTop);

            auto* title = new QLabel(f.title);
            title->setWordWrap(true);
            title->setProperty("role", "value");
            lay->addWidget(title, 0, 1);

            auto* detail = new QLabel(f.detail);
            detail->setWordWrap(true);
            detail->setProperty("role", "caption");
            lay->addWidget(detail, 1, 1);

            if (!f.fixLabel.isEmpty()) {
                auto* go = new QPushButton(f.fixLabel);
                go->setProperty("cta", "primary");
                const auto act = f.fix;
                connect(go, &QPushButton::clicked, this, [this, act] {
                    if (act) act();
                    QTimer::singleShot(400, this, &DiagnoseDialog::recheck);
                });
                lay->addWidget(go, 0, 2, 2, 1, Qt::AlignVCenter);
            }
            lay->setColumnStretch(1, 1);
            m_list->insertWidget(m_list->count() - 1, card);
        }
    };

    pactlAsync({ "list", "short", "sinks" }, this,
               [snap, finish](const QString& o) { snap->shortSinks = o; finish(); });
    pactlAsync({ "list", "short", "sources" }, this,
               [snap, finish](const QString& o) { snap->shortSources = o; finish(); });
    pactlAsync({ "-f", "json", "list", "sink-inputs" }, this,
               [snap, finish](const QString& o) { snap->sinkInputsJson = o; finish(); });
    pactlAsync({ "get-default-sink" }, this,
               [snap, finish](const QString& o) { snap->defaultSink = o; finish(); });
    pactlAsync({ "get-default-source" }, this,
               [snap, finish](const QString& o) { snap->defaultSource = o; finish(); });
}
