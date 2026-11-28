#include "buswidget.h"
#include "metrics.h"
#include "uihelpers.h"
#include "../engine/surround.h"

#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpacerItem>
#include <QVBoxLayout>
#include <cmath>

using namespace bb;

static bool eqProfileMatches(const EqProfile& a, const EqProfile& b)
{
    if (a.preamp != b.preamp || a.bands.size() != b.bands.size()) return false;
    for (size_t i = 0; i < a.bands.size(); ++i) {
        if (a.bands[i].on != b.bands[i].on || a.bands[i].type != b.bands[i].type
            || a.bands[i].freq != b.bands[i].freq || a.bands[i].gain != b.bands[i].gain
            || a.bands[i].q != b.bands[i].q)
            return false;
    }
    return true;
}

BusWidget::BusWidget(Shared* shm, int index, bool hardware, const QString& title, QWidget* parent)
    : QWidget(parent), m_shm(shm), m_index(index), m_hardware(hardware)
{
    setProperty("role", hardware ? "cardBusA" : "cardBusB");
    setAttribute(Qt::WA_StyledBackground, true);
    auto* root = new QVBoxLayout(this);
    m_root = root;
    root->setContentsMargins(bbui::gapS() + 1, bbui::gapS() + 2, bbui::gapS() + 1, bbui::gapS() + 2);
    root->setSpacing(bbui::gapS());

    {
        auto* hrow = new QHBoxLayout;
        hrow->setSpacing(bbui::gapXS());
        auto* tag = makeLabel(kBusLabel[index], "tag");
        tag->setFixedWidth(bbui::px(24));
        tag->setToolTip(hardware ? "Physical output bus" : "Virtual output bus");
        m_header = makeHeader(labelFor(shm, false, index, title),
                              hardware ? "headerA" : "headerB",
                              Qt::AlignLeft | Qt::AlignVCenter);
        installRename(m_header, shm, false, index, title, this);
        hrow->addWidget(tag);
        hrow->addWidget(m_header, 1);
        root->addLayout(hrow);
    }

    if (m_hardware) {
        m_device = new DeviceCombo;
        m_device->setMinimumWidth(bbui::px(90));
        m_device->setFixedHeight(bbui::rowH());
        m_device->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_device->addItem("- none -", QString());
        connect(m_device, &QComboBox::currentIndexChanged, this, [this](int) {
            emit routingChanged(m_index, m_device->currentData().toString());
        });
        root->addWidget(m_device);

        m_mode = new DeviceCombo;
        m_mode->setFixedHeight(bbui::rowH());
        m_mode->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        for (int m = 0; m < kBusModeCount; ++m) {
            const BusLayout& L = bus_layout(m);
            m_mode->addItem(m == kBusNormal
                                ? QString(L.name)
                                : QString("%1  (%2 ch)").arg(L.name).arg(L.channels), m);
            m_mode->setItemData(m_mode->count() - 1, QString(L.help), Qt::ToolTipRole);
        }
        connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i < 0) return;
            m_shm->bus[m_index].mode.store(m_mode->itemData(i).toInt());
            emit statusMessage(QString("%1 is now %2")
                                   .arg(m_header->text(),
                                        bus_layout(m_mode->itemData(i).toInt()).name));
        });
        root->addWidget(m_mode);
    } else {
        auto* vl = makeLabel(index == kPhysBuses ? "bb_b1" : "bb_b2", "caption");
        vl->setFixedHeight(bbui::rowH());
        vl->setToolTip("Virtual output: applications can record from this");
        root->addWidget(vl);
    }

    BusParams& p = m_shm->bus[m_index];
    {
        auto* eqBay = new QFrame;
        eqBay->setProperty("role", "bay");
        auto* eqLay = new QVBoxLayout(eqBay);
        eqLay->setContentsMargins(bbui::px(5), bbui::px(5), bbui::px(5), bbui::px(5));
        eqLay->setSpacing(bbui::gapXS());

        auto* row = new QHBoxLayout;
        row->setSpacing(bbui::gapXS());
        auto* eqPair = new QHBoxLayout;
        eqPair->setSpacing(1);
        m_eq   = makeToggle("EQ",   "eq");
        m_eq->setToolTip("Left-click: enable/bypass.  Right-click or \u2026: edit the 12 bands.");
        m_eq->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_eq, &QPushButton::customContextMenuRequested, this,
                [this](const QPoint&) { emit eqEditRequested(m_index); });
        m_eqEdit = new QPushButton("\u2026");
        m_eqEdit->setObjectName("busEqEdit");
        m_eqEdit->setProperty("role", "splitEdit");
        m_eqEdit->setFixedHeight(bbui::rowH());
        m_eqEdit->setFixedWidth(bbui::px(18));
        m_eqEdit->setToolTip("Open 12-band parametric EQ editor");
        connect(m_eqEdit, &QPushButton::clicked, this, [this] { emit eqEditRequested(m_index); });
        eqPair->addWidget(m_eq, 1);
        eqPair->addWidget(m_eqEdit);

        m_mono = makeToggle("MONO", "mono");
        m_mute = makeToggle("MUTE", "mute");
        connect(m_eq,   &QPushButton::toggled, this, [&p](bool b){ p.eq.on.store(b ? 1 : 0); });
        connect(m_mono, &QPushButton::toggled, this, [&p](bool b){ p.mono.store(b ? 1 : 0); });
        connect(m_mute, &QPushButton::toggled, this, [&p](bool b){ p.mute.store(b ? 1 : 0); });
        row->addLayout(eqPair, 1); row->addWidget(m_mono, 1);
        eqLay->addLayout(row);
        eqLay->addWidget(m_mute);

        m_thumb = new EqThumb;
        m_thumb->setClickHandler([this] { emit eqEditRequested(m_index); });
        eqLay->addWidget(m_thumb, 0);
        root->addWidget(eqBay);
    }
    {
        m_lead = new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Fixed);
        root->addItem(m_lead);

        auto* faderBay = new QFrame;
        faderBay->setProperty("role", "faderBay");
        auto* row = new QHBoxLayout(faderBay);
        row->setContentsMargins(bbui::px(4), bbui::px(4), bbui::px(4), bbui::px(4));
        row->setSpacing(bbui::px(2));
        m_fader = new Fader(-600, 120, 0);
        m_meter = new LevelMeter(kChan);
        m_fader->setFixedHeight(bbui::travel());
        m_meter->setFixedHeight(bbui::travel());
        m_meter->setToolTip("Click to clear this bus's clip indicator");
        m_meter->setClickHandler([this] {
            m_shm->meters.bus_clip[m_index].store(0, std::memory_order_relaxed);
        });
        connect(m_fader, &Fader::valueChanged, this, [this, &p](int v) {
            p.gain_db.store(sliderDb(v));
            m_gainLbl->setText(QString::asprintf("%+.1f dB", sliderDb(v)));
        });
        row->addStretch(); row->addWidget(m_fader); row->addWidget(m_meter); row->addStretch();
        root->addWidget(faderBay, 0);
    }
    m_gainLbl = makeLabel("+0.0 dB", "gain");
    m_gainLbl->setCursor(Qt::PointingHandCursor);
    m_gainLbl->setToolTip("Double-click to reset gain to 0.0 dB");
    m_gainLbl->installEventFilter(this);
    root->addWidget(m_gainLbl);

    m_lufs = makeLabel("-- LUFS", "caption");
    m_lufs->setAlignment(Qt::AlignHCenter);
    m_lufs->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_lufs, &QLabel::customContextMenuRequested, this, [this](const QPoint&) {
        send_cmd(m_shm, kCmdResetLoudness);
        emit statusMessage("Integrated loudness measurement restarted");
    });
    root->addWidget(m_lufs);
    if (m_hardware) {
        m_streamTag = makeLabel("", "caption");
        m_streamTag->setAlignment(Qt::AlignHCenter);
        m_streamTag->setFixedHeight(bbui::rowH());
        root->addWidget(m_streamTag);
    }
    root->addStretch(1);
    setMinimumWidth(bbui::px(108));
}

void BusWidget::setLive(bool live) { m_meter->setStale(!live); }

bool BusWidget::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_gainLbl && e->type() == QEvent::MouseButtonDblClick) {
        auto* me = static_cast<QMouseEvent*>(e);
        if (me->button() == Qt::LeftButton && m_fader) {
            m_fader->setValue(0);
            return true;
        }
    }
    return QWidget::eventFilter(o, e);
}

void BusWidget::setTravel(int px)
{
    if (m_fader->height() == px) return;
    m_fader->setFixedHeight(px);
    m_meter->setFixedHeight(px);
}

int BusWidget::meterTop() const { return m_meter->mapTo(this, QPoint(0, 0)).y(); }
int BusWidget::leadPad() const  { return m_lead ? m_lead->geometry().height() : 0; }

void BusWidget::setLeadPad(int px)
{
    if (!m_lead || px < 0) return;
    if (m_lead->sizeHint().height() == px) return;
    m_lead->changeSize(0, px, QSizePolicy::Minimum, QSizePolicy::Fixed);
    m_root->invalidate();
}

void BusWidget::setDeviceList(const QStringList& ids, const QStringList& labels)
{
    if (!m_device) return;
    const QString keep = m_device->currentData().toString();
    QSignalBlocker block(m_device);
    m_device->clear();
    m_device->addItem("- none -", QString());
    for (int i = 0; i < ids.size(); ++i) m_device->addItem(labels.value(i), ids.at(i));
    const int idx = m_device->findData(keep);
    m_device->setCurrentIndex(idx >= 0 ? idx : 0);
}

void BusWidget::setDeviceValue(const QString& id)
{
    if (!m_device) return;
    QSignalBlocker block(m_device);
    int idx = m_device->findData(id);
    m_missing = false;
    if (idx < 0 && !id.isEmpty()) {
        m_device->addItem("missing  -  " + id, id);
        idx = m_device->count() - 1;
    }
    if (idx > 0) m_missing = m_device->itemText(idx).startsWith("missing  -  ");
    restyle(m_device, "bad", m_missing);
    m_device->setCurrentIndex(idx >= 0 ? idx : 0);
    m_device->setToolTip(m_device->currentIndex() > 0
        ? m_device->currentText() + "\n" + m_device->currentData().toString()
        : QString("No device assigned"));
}

QString BusWidget::deviceValue() const
{
    return m_device ? m_device->currentData().toString() : QString();
}

void BusWidget::pullFromShm()
{
    BusParams& p = m_shm->bus[m_index];
    if (!m_fader->isDragging()) {
        const int fv = dbSlider(p.gain_db.load());
        if (m_fader->value() != fv) {
            QSignalBlocker blk(m_fader);
            m_fader->setValue(fv);
        }
    }
    auto setBtn = [](QPushButton* b, bool on) {
        if (!b || b->isChecked() == on) return;
        QSignalBlocker blk(b);
        b->setChecked(on);
    };
    setBtn(m_eq,   p.eq.on.load() != 0);
    setBtn(m_mono, p.mono.load() != 0);
    setBtn(m_mute, p.mute.load() != 0);

    const QString gainTxt = QString::asprintf("%+.1f dB", p.gain_db.load());
    if (m_gainLbl->text() != gainTxt) m_gainLbl->setText(gainTxt);
    const QString hdrTxt = labelFor(m_shm, false, m_index, kBusLabel[m_index]);
    if (m_header->text() != hdrTxt) m_header->setText(hdrTxt);

    if (m_mode) {
        int m = p.mode.load();
        if (m < 0 || m >= kBusModeCount) m = kBusNormal;
        if (m_mode->currentIndex() != m) {
            QSignalBlocker block(m_mode);
            m_mode->setCurrentIndex(m);
        }
        const BusLayout& L = bus_layout(m);
        const QString tip = QString("%1\n%2\n\nChanging this republishes the bus with "
                                    "%3 channel%4, so the device it drives has to accept "
                                    "that layout.")
                                .arg(L.name, L.help).arg(L.channels)
                                .arg(L.channels == 1 ? "" : "s");
        if (m_mode->toolTip() != tip) m_mode->setToolTip(tip);
    }

    if (m_thumb) {
        const EqProfile prof = eq_capture(p.eq);
        const bool eqOn = p.eq.on.load() != 0;
        const int n = qMax(2, m_thumb->width() / 2);
        if (!m_thumbValid || eqOn != m_lastThumbOn || n != m_lastThumbN
            || !eqProfileMatches(prof, m_lastThumbProf)) {
            QVector<float> curve(n);
            for (int i = 0; i < n; ++i) {
                const double f = 20.0 * std::pow(1000.0, double(i) / (n - 1));
                curve[i] = eq_response_db(prof, float(f)) + prof.preamp;
            }
            m_thumb->setCurve(curve, eqOn);
            m_lastThumbProf = prof;
            m_lastThumbOn = eqOn;
            m_lastThumbN = n;
            m_thumbValid = true;
        }
    }
}

void BusWidget::refreshMeters()
{
    if (m_lufs) {
        const float sh = m_shm->meters.bus_lufs_s[m_index].load(std::memory_order_relaxed);
        const float in = m_shm->meters.bus_lufs_i[m_index].load(std::memory_order_relaxed);
        const QString t = sh <= -70.0f ? QString("-- LUFS")
                                       : QString::asprintf("%.1f LUFS", sh);
        if (m_lufs->text() != t) m_lufs->setText(t);
        const int lufsI10 = (in <= -70.0f) ? -9999 : qRound(in * 10.0f);
        if (lufsI10 != m_lastLufsI10) {
            m_lastLufsI10 = lufsI10;
            m_lufs->setToolTip(
                QString("Short-term loudness, the rolling three seconds.\n"
                        "Integrated since the last reset: %1\n\n"
                        "Right-click to start the integrated measurement again.")
                    .arg(in <= -70.0f ? QString("not enough audio yet")
                                      : QString::asprintf("%.1f LUFS", in)));
        }
    }

    if (m_streamTag) {
        QString t, tip;
        if (m_shm->stream.bus.load(std::memory_order_relaxed) == m_index) {
            const BusParams& p = m_shm->bus[m_index];
            t = p.prefader.load() ? "STREAM \u00B7 PRE" : "STREAM";
            tip = p.prefader.load()
                ? "Your viewers hear this bus. It takes each strip at its STREAM send, "
                  "not its fader."
                : "Your viewers hear this bus. It follows the strip faders; make it "
                  "pre-fader in Engine \u25B8 Stream\u2026 to give the stream its own levels.";
            if (p.al_on.load()) {
                t += QString::asprintf(" \u00B7 AL %+.0f", m_shm->meters.bus_al_db[m_index].load());
                tip += "\nAuto-level is riding it to a steady loudness.";
            }
        }
        if (m_streamTag->text() != t) m_streamTag->setText(t);
        if (m_streamTag->toolTip() != tip) m_streamTag->setToolTip(tip);
    }

    float v[kChan];
    for (int c = 0; c < kChan; ++c)
        v[c] = m_shm->meters.bus_out[m_index][c].load(std::memory_order_relaxed);
    m_meter->setLevels(v, kChan);
    m_meter->setClipped(m_shm->meters.bus_clip[m_index].load(std::memory_order_relaxed) != 0);
}
