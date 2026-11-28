#include "recorderwidget.h"
#include "metrics.h"
#include "uihelpers.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>
#include <cstdio>

using namespace bb;

void RecorderWidget::sendCmd(int cmd)
{
    send_cmd(m_shm, (Command)cmd);
}

void RecorderWidget::writePaths()
{
    ShmWriteLock lk;
    seqlock_write_begin(m_shm->rec.cfg_seq);
    std::snprintf(m_shm->rec.rec_path,  kNameLen, "%s", m_recPath->text().toUtf8().constData());
    std::snprintf(m_shm->rec.play_path, kNameLen, "%s", m_playPath->text().toUtf8().constData());
    seqlock_write_end(m_shm->rec.cfg_seq);
}

RecorderWidget::RecorderWidget(Shared* shm, QWidget* parent)
    : QWidget(parent), m_shm(shm)
{
    setProperty("role", "card");
    setAttribute(Qt::WA_StyledBackground, true);
    m_pulse.start();

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(bbui::gapM(), bbui::gapS(), bbui::gapM(), bbui::gapS());
    root->setSpacing(bbui::gapM());

    auto* g = new QGridLayout;
    g->setHorizontalSpacing(bbui::gapS());
    g->setVerticalSpacing(bbui::gapXS());
    root->addLayout(g, 1);

    {
        auto* title = makeLabel("TRANSPORT", "secTitle", Qt::AlignLeft | Qt::AlignVCenter);
        g->addWidget(title, 0, 0, 2, 1);
    }

    auto fileRow = [&](int row, const QString& caption, QLineEdit*& field,
                       const QString& placeholder, std::function<void()> browse) {
        g->addWidget(makeLabel(caption, "caption", Qt::AlignRight | Qt::AlignVCenter), row, 1);
        field = new QLineEdit;
        field->setMinimumWidth(bbui::px(180));
        field->setPlaceholderText(placeholder);
        field->setAlignment(Qt::AlignRight);
        field->setFixedHeight(bbui::rowH());
        connect(field, &QLineEdit::editingFinished, this, [this] { writePaths(); });
        g->addWidget(field, row, 2);
        auto* b = new QPushButton("...");
        b->setFixedWidth(bbui::px(28));
        b->setFixedHeight(bbui::rowH());
        b->setToolTip("Browse");
        connect(b, &QPushButton::clicked, this, browse);
        g->addWidget(b, row, 3);
    };

    fileRow(0, "REC FILE", m_recPath, "where to record to", [this] {
        const QString f = QFileDialog::getSaveFileName(this, "Record to", m_recPath->text(),
                                                       "WAV audio (*.wav)");
        if (!f.isEmpty()) { m_recPath->setText(f); writePaths(); }
    });
    m_recPath->setText(QDir::homePath() + "/betterbanana-take.wav");

    fileRow(1, "PLAY FILE", m_playPath, "a file to play into the mixer", [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Play file", QDir::homePath(),
                                    "Audio (*.wav *.flac *.ogg *.aiff);;All files (*)");
        if (!f.isEmpty()) { m_playPath->setText(f); writePaths(); }
    });

    {
        auto* from = new QHBoxLayout;
        from->setSpacing(bbui::gapXS());
        from->addWidget(makeLabel("FROM", "caption", Qt::AlignRight | Qt::AlignVCenter));
        m_srcBus = new QComboBox;
        for (int b = 0; b < kBuses; ++b) m_srcBus->addItem(kBusLabel[b]);
        m_srcBus->setCurrentIndex(m_shm->rec.source_bus.load());
        m_srcBus->setFixedHeight(bbui::rowH());
        m_srcBus->setToolTip("Which bus is recorded");
        connect(m_srcBus, &QComboBox::currentIndexChanged, this,
                [this](int i) { m_shm->rec.source_bus.store(i); });
        from->addWidget(m_srcBus, 1);
        g->addLayout(from, 0, 4);
    }

    m_rec = makeToggle("● REC", "rec");
    m_rec->setMinimumWidth(bbui::px(70));
    connect(m_rec, &QPushButton::clicked, this, [this] {
        writePaths();
        sendCmd(m_shm->rec.state.load() == kRecRecording ? kCmdRecStop : kCmdRecStart);
    });
    g->addWidget(m_rec, 0, 5);

    m_play = makeToggle("▶ PLAY", "accent");
    connect(m_play, &QPushButton::clicked, this, [this] {
        writePaths();
        sendCmd(m_shm->rec.state.load() == kRecPlaying ? kCmdPlayStop : kCmdPlayStart);
    });
    g->addWidget(m_play, 1, 4);

    m_loop = makeToggle("LOOP", "accent");
    m_loop->setMinimumWidth(bbui::px(70));
    connect(m_loop, &QPushButton::toggled, this,
            [this](bool b) { m_shm->rec.loop.store(b ? 1 : 0); });
    g->addWidget(m_loop, 1, 5);

    g->setColumnStretch(2, 1);

    {
        auto* col = new QVBoxLayout;
        col->setSpacing(bbui::gapXS());
        col->addStretch();
        col->addWidget(makeLabel("PLAYBACK TO", "caption"));
        auto* r = new QHBoxLayout;
        r->setSpacing(bbui::gapXS() - 1);
        for (int b = 0; b < kBuses; ++b) {
            auto* btn = makeToggle(kBusLabel[b], b < kPhysBuses ? "busA" : "busB",
                                   bbui::px(19));
            btn->setProperty("bus", b);
            btn->setChecked(m_shm->rec.bus_on[b].load() != 0);
            connect(btn, &QPushButton::toggled, this,
                    [this, b](bool on) { m_shm->rec.bus_on[b].store(on ? 1 : 0); });
            m_busBtns.push_back(btn);
            r->addWidget(btn);
        }
        col->addLayout(r);
        col->addStretch();
        root->addLayout(col);
    }

    {
        auto* col = new QVBoxLayout;
        col->setSpacing(bbui::gapXS());
        col->addStretch();
        m_time = makeLabel("--:--", "gain", Qt::AlignHCenter);
        m_time->setMinimumWidth(bbui::px(112));
        col->addWidget(m_time);
        m_progress = new QProgressBar;
        m_progress->setTextVisible(false);
        m_progress->setFixedHeight(bbui::px(6));
        m_progress->setRange(0, 1000);
        m_progress->setValue(0);
        col->addWidget(m_progress);
        m_status = makeLabel("idle", "caption", Qt::AlignHCenter);
        col->addWidget(m_status);
        col->addStretch();
        root->addLayout(col);
    }

    {
        m_meter = new LevelMeter(kChan);
        m_meter->setFixedHeight(bbui::px(48));
        m_meter->setToolTip("The bus being recorded");
        root->addWidget(m_meter, 0, Qt::AlignVCenter);
    }

    {
        auto* gr = new QHBoxLayout;
        gr->setSpacing(bbui::gapXS());
        gr->addWidget(makeLabel("GAIN", "caption", Qt::AlignRight | Qt::AlignVCenter));
        m_gain = new Knob(-600, 120, 0, true, " dB");
        m_gain->setToolTip("Level of the file played into the mixer");
        connect(m_gain, &Knob::valueChanged, this,
                [this](int v) { m_shm->rec.gain_db.store(v / 10.0f); });
        gr->addWidget(m_gain);
        root->addLayout(gr);
    }
}

void RecorderWidget::refresh()
{
    const int st = m_shm->rec.state.load();
    const uint32_t wr = m_shm->rec.frames_written.load();
    const uint32_t pl = m_shm->rec.frames_played.load();
    const uint32_t tot = m_shm->rec.total_frames.load();

    if (m_rec->isChecked() != (st == kRecRecording)) {
        QSignalBlocker b(m_rec);
        m_rec->setChecked(st == kRecRecording);
    }
    {
        const bool recording = (st == kRecRecording);
        const bool lit = !recording || (m_pulse.elapsed() % 1000) < 620;
        const char* want = lit ? "rec" : "recdim";
        if (m_rec->property("role").toString() != QLatin1String(want)) {
            m_rec->setProperty("role", want);
            m_rec->style()->unpolish(m_rec);
            m_rec->style()->polish(m_rec);
        }
    }
    if (m_play->isChecked() != (st == kRecPlaying)) {
        QSignalBlocker b(m_play);
        m_play->setChecked(st == kRecPlaying);
    }
    const bool loopOn = m_shm->rec.loop.load() != 0;
    if (m_loop->isChecked() != loopOn) {
        QSignalBlocker b(m_loop);
        m_loop->setChecked(loopOn);
    }

    auto mmss = [](uint32_t fr) {
        const uint32_t s = fr / 48000;
        return QString::asprintf("%u:%02u", s / 60, s % 60);
    };
    const int err = m_shm->rec.err.load();

    restyle(m_recPath,  "bad", err == 1);
    restyle(m_playPath, "bad", err == 2);

    QString statusTxt;
    if (err == 1)      statusTxt = "cannot open the record file";
    else if (err == 2) statusTxt = "cannot open the playback file";
    else if (st == kRecRecording) statusTxt = "recording";
    else if (st == kRecPlaying)   statusTxt = "playing";
    else if (wr) statusTxt = "stopped";
    else statusTxt = "idle";
    if (m_status->text() != statusTxt) m_status->setText(statusTxt);

    QString timeTxt;
    if (st == kRecRecording)   timeTxt = mmss(wr);
    else if (st == kRecPlaying) timeTxt = mmss(pl) + " / " + mmss(tot);
    else if (wr)                timeTxt = mmss(wr);
    else                        timeTxt = "--:--";
    if (m_time->text() != timeTxt) m_time->setText(timeTxt);

    const bool showProg = (st == kRecPlaying && tot > 0);
    const int progVal = showProg ? int(qBound<double>(0, 1000.0 * pl / tot, 1000)) : 0;
    if (m_progress->value() != progVal) m_progress->setValue(progVal);
    if (m_progress->isVisible() != showProg) m_progress->setVisible(showProg);

    if (st == kRecRecording) {
        const int b = qBound(0, m_shm->rec.source_bus.load(), kBuses - 1);
        float v[kChan];
        for (int c = 0; c < kChan; ++c)
            v[c] = m_shm->meters.bus_out[b][c].load(std::memory_order_relaxed);
        m_meter->setStale(false);
        m_meter->setLevels(v, kChan);
    } else {
        m_meter->setStale(true);
    }

    const bool canRec  = !m_recPath->text().trimmed().isEmpty();
    const bool canPlay = !m_playPath->text().trimmed().isEmpty();
    if (m_rec->isEnabled()  != canRec)  m_rec->setEnabled(canRec);
    if (m_play->isEnabled() != canPlay) m_play->setEnabled(canPlay);
    if (m_loop->isEnabled() != canPlay) m_loop->setEnabled(canPlay);

    for (int b = 0; b < m_busBtns.size(); ++b) {
        const bool on = m_shm->rec.bus_on[b].load() != 0;
        if (m_busBtns[b]->isChecked() != on) {
            QSignalBlocker blk(m_busBtns[b]);
            m_busBtns[b]->setChecked(on);
        }
    }
}
