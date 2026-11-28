#include "stripwidget.h"
#include "metrics.h"
#include "theme.h"
#include "uihelpers.h"
#include "../common/preset.h"
#include "../common/streamsetup.h"

#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpacerItem>
#include <QVBoxLayout>
#include <cmath>

using namespace bb;

Knob* StripWidget::addKnob(QGridLayout* g, int col, const QString& name,
                           int lo, int hi, int def, bool bipolar)
{
    auto* k = new Knob(lo, hi, def, bipolar, QString());
    auto* cap = makeHeader(name, "knobcap");
    cap->setToolTip(name == "AUDIB" ? "Audibility: Voicemeeter's intelligibility lift"
                                    : name);
    g->addWidget(cap, 0, col);
    g->addWidget(k, 1, col, Qt::AlignHCenter);
    return k;
}

StripWidget::StripWidget(Shared* shm, int index, bool hardware, const QString& title, QWidget* parent)
    : QWidget(parent), m_shm(shm), m_index(index), m_hardware(hardware)
{
    setProperty("role", hardware ? "cardHwIn" : "cardVirtIn");
    setAttribute(Qt::WA_StyledBackground, true);
    auto* root = new QVBoxLayout(this);
    m_root = root;
    root->setContentsMargins(bbui::gapS() + 2, bbui::gapS() + 2, bbui::gapS() + 2, bbui::gapS() + 2);
    root->setSpacing(bbui::gapS());

    {   // Scribble strip row: compact channel badge + renameable name plate
        static const char* const kBadge[kStrips] = { "IN 1", "IN 2", "IN 3", "V1", "V2", "V3" };
        auto* hrow = new QHBoxLayout;
        hrow->setSpacing(bbui::gapXS());
        auto* tag = makeLabel(kBadge[index], "tag");
        tag->setToolTip(hardware ? "Hardware input channel" : "Virtual mixer input");
        m_header = makeHeader(labelFor(shm, true, index, title), "header",
                              Qt::AlignLeft | Qt::AlignVCenter);
        installRename(m_header, shm, true, index, title, this);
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
        m_device->setToolTip("Right-click to remember this strip's settings for "
                             "whichever device is selected");
        m_device->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_device, &QComboBox::customContextMenuRequested, this,
                [this](const QPoint& pos) { deviceMenu(pos); });
        connect(m_device, &QComboBox::currentIndexChanged, this, [this](int) {
            emit routingChanged(m_index, m_device->currentData().toString());
        });
        root->addWidget(m_device);
    } else {
        static const char* const sink[kVirtStrips] = { "bb_vaio", "bb_aux", "bb_vaio3" };
        static const char* const tip[kVirtStrips] = {
            "Virtual input: whatever plays into BetterBanana VAIO",
            "Virtual input: whatever plays into BetterBanana AUX",
            "Virtual input: whatever plays into BetterBanana VAIO3 (a media player of its own)",
        };
        auto* vl = makeLabel(sink[index - kHwStrips], "caption");
        vl->setFixedHeight(bbui::rowH());
        vl->setToolTip(tip[index - kHwStrips]);
        root->addWidget(vl);
    }

    StripParams& p = m_shm->strip[m_index];

    auto* dspBay = new QFrame;
    dspBay->setProperty("role", "bay");
    m_dspPanel = dspBay;
    auto* dspLay = new QVBoxLayout(dspBay);
    dspLay->setContentsMargins(bbui::px(4), bbui::px(5), bbui::px(4), bbui::px(5));
    dspLay->setSpacing(bbui::gapS());

    if (m_hardware) {
        auto* g = new QGridLayout;
        g->setSpacing(bbui::gapXS());
        m_gate = addKnob(g, 0, "GATE",  0, 100, 0, false);
        m_comp = addKnob(g, 1, "COMP",  0, 100, 0, false);
        m_aud  = addKnob(g, 2, "AUDIB", 0, 100, 0, false);
        connect(m_gate, &Knob::valueChanged, this, [&p](int v){ p.gate.store(v / 10.0f); });
        connect(m_comp, &Knob::valueChanged, this, [&p](int v){ p.comp.store(v / 10.0f); });
        connect(m_aud,  &Knob::valueChanged, this, [&p](int v){ p.audibility.store(v / 10.0f); });
        m_gateGr = new ReductionBar(ReductionBar::Gate);
        m_compGr = new ReductionBar(ReductionBar::Comp);
        m_gateGr->setToolTip("Gate attenuation");
        m_compGr->setToolTip("Compressor gain reduction");
        auto* grRow = new QHBoxLayout;
        grRow->setSpacing(bbui::gapXS());
        grRow->addWidget(m_gateGr, 1);
        grRow->addWidget(m_compGr, 1);
        g->addLayout(grRow, 2, 0, 1, 3);
        dspLay->addLayout(g);

        auto* sep = new QFrame;
        sep->setProperty("role", "hsep");
        dspLay->addWidget(sep);
    }

    {   // 3-band tone EQ (collapsible together with dynamics)
        auto* g = new QGridLayout;
        g->setSpacing(bbui::gapXS());
        m_eqLo  = addKnob(g, 0, "LOW",  -120, 120, 0, true);
        m_eqMid = addKnob(g, 1, "MID",  -120, 120, 0, true);
        m_eqHi  = addKnob(g, 2, "HIGH", -120, 120, 0, true);
        connect(m_eqLo,  &Knob::valueChanged, this, [&p](int v){ p.eq_low.store(v / 10.0f); });
        connect(m_eqMid, &Knob::valueChanged, this, [&p](int v){ p.eq_mid.store(v / 10.0f); });
        connect(m_eqHi,  &Knob::valueChanged, this, [&p](int v){ p.eq_high.store(v / 10.0f); });
        dspLay->addLayout(g);
    }
    root->addWidget(dspBay);

    {   // Split parametric EQ and Voice FX toggle + direct edit buttons.
        auto* row = new QHBoxLayout;
        row->setSpacing(bbui::gapXS());

        auto* eqPair = new QHBoxLayout;
        eqPair->setSpacing(1);
        m_eqBtn = makeToggle("EQ", "eq");
        m_eqBtn->setToolTip("Twelve-band parametric EQ, after the tone knobs.\n"
                            "Left-click: enable/bypass.  Right-click or \u2026: edit.");
        m_eqBtn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_eqBtn, &QPushButton::customContextMenuRequested, this,
                [this](const QPoint&) { emit eqEditRequested(m_index); });
        connect(m_eqBtn, &QPushButton::toggled, this, [&p](bool b){ p.eq.on.store(b ? 1 : 0); });
        m_eqEdit = new QPushButton("\u2026");
        m_eqEdit->setObjectName("stripEqEdit");
        m_eqEdit->setProperty("role", "splitEdit");
        m_eqEdit->setFixedHeight(bbui::rowH());
        m_eqEdit->setFixedWidth(bbui::px(18));
        m_eqEdit->setToolTip("Open 12-band parametric EQ editor");
        connect(m_eqEdit, &QPushButton::clicked, this, [this] { emit eqEditRequested(m_index); });
        eqPair->addWidget(m_eqBtn, 1);
        eqPair->addWidget(m_eqEdit);
        row->addLayout(eqPair, 1);

        auto* fxPair = new QHBoxLayout;
        fxPair->setSpacing(1);
        m_fxBtn = makeToggle("FX", "solo");
        m_fxBtn->setToolTip("Voice changer: pitch, drive, ring mod, crush, chorus, echo.\n"
                            "Left-click: enable/bypass.  Right-click or \u2026: edit.");
        m_fxBtn->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_fxBtn, &QPushButton::customContextMenuRequested, this,
                [this](const QPoint&) { emit fxEditRequested(m_index); });
        connect(m_fxBtn, &QPushButton::toggled, this, [&p](bool b){ p.fx.on.store(b ? 1 : 0); });
        m_fxEdit = new QPushButton("\u2026");
        m_fxEdit->setObjectName("stripFxEdit");
        m_fxEdit->setProperty("role", "splitEdit");
        m_fxEdit->setFixedHeight(bbui::rowH());
        m_fxEdit->setFixedWidth(bbui::px(18));
        m_fxEdit->setToolTip("Open Voice Changer & FX editor");
        connect(m_fxEdit, &QPushButton::clicked, this, [this] { emit fxEditRequested(m_index); });
        fxPair->addWidget(m_fxBtn, 1);
        fxPair->addWidget(m_fxEdit);
        row->addLayout(fxPair, 1);

        root->addLayout(row);
    }

    {   // Mono / Solo, then Mute across the full width.
        auto* row = new QHBoxLayout;
        row->setSpacing(bbui::gapXS());
        m_mono = makeToggle("MONO", "mono");
        m_solo = makeToggle("SOLO", "solo");
        m_mute = makeToggle("MUTE", "mute");
        connect(m_mono, &QPushButton::toggled, this, [&p](bool b){ p.mono.store(b ? 1 : 0); });
        connect(m_solo, &QPushButton::toggled, this, [&p](bool b){ p.solo.store(b ? 1 : 0); });
        connect(m_mute, &QPushButton::toggled, this, [&p](bool b){ p.mute.store(b ? 1 : 0); });
        row->addWidget(m_mono); row->addWidget(m_solo);
        root->addLayout(row);
        root->addWidget(m_mute);
    }

    {   // Fader + meter inside recessed fader bay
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
        m_meter->setToolTip("Click to clear this strip's clip indicator");
        m_meter->setClickHandler([this] {
            m_shm->meters.strip_clip[m_index].store(0, std::memory_order_relaxed);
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
    m_duckGr = new ReductionBar(ReductionBar::Duck);
    m_duckGr->setToolTip("Ducker attenuation");
    root->addWidget(m_duckGr);

    {   // Pan, Stream Send & Bus Matrix bay
        auto* routBay = new QFrame;
        routBay->setProperty("role", "bay");
        auto* routLay = new QVBoxLayout(routBay);
        routLay->setContentsMargins(bbui::px(5), bbui::px(5), bbui::px(5), bbui::px(5));
        routLay->setSpacing(bbui::gapS());

        m_pan = new XYPad;
        m_pan->setFixedHeight(bbui::px(32));
        m_pan->setToolTip("Pan. Double-click to centre.");
        connect(m_pan, &XYPad::valuesChanged, this, [&p](int x, int) {
            p.pan_x.store(x / 100.0f);
        });
        routLay->addWidget(m_pan);

        auto* g = new QGridLayout;
        g->setSpacing(0);
        m_send = addKnob(g, 0, "STREAM", -600, 120, 0, true);
        m_send->setFormatter([](int v) {
            return v <= -600 ? QString("off") : QString::asprintf("%+.1f dB", v / 10.0);
        });
        connect(m_send, &Knob::valueChanged, this, [this](int v) {
            const int sb = m_shm->stream.bus.load(std::memory_order_relaxed);
            if (sb < 0 || sb >= kPhysBuses || !m_shm->strip[m_index].bus_on[sb].load()) return;
            if (!m_shm->bus[sb].prefader.load()) {
                set_prefader(m_shm, sb, true);
                emit statusMessage(QString("%1 is now pre-fader: the STREAM knobs set what viewers "
                                           "hear, the faders what you hear. Ctrl+Z undoes it.")
                                       .arg(kBusLabel[sb]));
            }
            m_shm->strip[m_index].send_db[sb].store(clamp_send(v / 10.0f));
        });
        m_send->installEventFilter(this);
        routLay->addLayout(g);

        auto* busBox = new QVBoxLayout;
        busBox->setSpacing(bbui::gapXS());
        auto* rowA = new QHBoxLayout; rowA->setSpacing(bbui::gapXS());
        auto* rowB = new QHBoxLayout; rowB->setSpacing(bbui::gapXS());
        for (int b = 0; b < kBuses; ++b) {
            auto* btn = makeToggle(kBusLabel[b], b < kPhysBuses ? "busA" : "busB",
                                   bbui::px(19));
            btn->setProperty("bus", b);
            btn->setChecked(p.bus_on[b].load() != 0);
            connect(btn, &QPushButton::toggled, this, [&p, b](bool on){ p.bus_on[b].store(on ? 1 : 0); });
            m_busBtns.push_back(btn);
            (b < kPhysBuses ? rowA : rowB)->addWidget(btn);
        }
        busBox->addLayout(rowA);
        busBox->addLayout(rowB);
        routLay->addLayout(busBox);

        root->addWidget(routBay);
    }
    setMinimumWidth(bbui::px(118));
}

int StripWidget::meterTop() const { return m_meter->mapTo(this, QPoint(0, 0)).y(); }
int StripWidget::leadPad() const  { return m_lead ? m_lead->geometry().height() : 0; }

void StripWidget::setLeadPad(int px)
{
    if (!m_lead || px < 0) return;
    if (m_lead->sizeHint().height() == px) return;
    m_lead->changeSize(0, px, QSizePolicy::Minimum, QSizePolicy::Fixed);
    m_root->invalidate();
}

void StripWidget::setTravel(int px)
{
    if (m_fader->height() == px) return;
    m_fader->setFixedHeight(px);
    m_meter->setFixedHeight(px);
}

void StripWidget::setDspVisible(bool on)
{
    if (!m_dspPanel || (!m_dspPanel->isHidden()) == on) return;
    m_dspPanel->setVisible(on);
    if (m_root) m_root->invalidate();
}

bool StripWidget::isDspVisible() const
{
    return !m_dspPanel || !m_dspPanel->isHidden();
}

void StripWidget::setDimmed(bool d)
{
    if (d == m_dimmed) return;
    m_dimmed = d;
    restyle(this, "dim", d);
}

void StripWidget::setLive(bool live)
{
    m_meter->setStale(!live);
    if (live) return;
    for (ReductionBar* b : { m_gateGr, m_compGr, m_duckGr })
        if (b) b->setAmount(0.0f);
}

void StripWidget::setAttached(bool a)
{
    if (a == m_attached) return;
    m_attached = a;
    restyle(m_header, "nodev", !a);
    m_header->setToolTip(a ? QObject::tr("Double-click or right-click to rename")
                           : "This strip has a device selected but nothing is "
                             "attached to it right now.");
}

void StripWidget::refreshBusTips(const QStringList& names)
{
    for (int b = 0; b < m_busBtns.size() && b < names.size(); ++b) {
        const QString want = QString("Send this strip to %1  (%2)")
                                 .arg(names.at(b), kBusLabel[b]);
        if (m_busBtns[b]->toolTip() != want) m_busBtns[b]->setToolTip(want);
    }
}

void StripWidget::setDeviceList(const QStringList& ids, const QStringList& labels)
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

void StripWidget::deviceMenu(const QPoint& pos)
{
    if (!m_device) return;
    const QString dev = deviceValue();
    QMenu m;
    if (dev.isEmpty()) {
        QAction* a = m.addAction("Assign a device first");
        a->setEnabled(false);
        m.exec(m_device->mapToGlobal(pos));
        return;
    }
    const bool known = has_strip_for_device(dev.toStdString());
    QAction* rem = m.addAction(known ? "Update the settings remembered for this device"
                                     : "Remember these settings for this device");
    rem->setToolTip("Gate, compressor, EQ, level and pan - but not the bus "
                    "assignment, which belongs to the mix rather than to the device");
    QAction* fgt = known ? m.addAction("Forget them") : nullptr;
    m.addSeparator();
    QAction* info = m.addAction(dev);
    info->setEnabled(false);

    QAction* got = m.exec(m_device->mapToGlobal(pos));
    if (got == rem) {
        if (save_strip_for_device(m_shm, m_index, dev.toStdString()))
            emit statusMessage("Remembered these settings for " + dev +
                               " - they come back whenever this strip is set to it");
        else
            emit statusMessage("Could not write " +
                QString::fromStdString(device_strip_path(dev.toStdString())));
    } else if (fgt && got == fgt) {
        if (forget_strip_for_device(dev.toStdString()))
            emit statusMessage("Forgot the settings remembered for " + dev);
    }
}

void StripWidget::setDeviceValue(const QString& id)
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

QString StripWidget::deviceValue() const
{
    return m_device ? m_device->currentData().toString() : QString();
}

void StripWidget::pullFromShm()
{
    StripParams& p = m_shm->strip[m_index];
    auto setK = [](Knob* k, int v) {
        if (!k || k->isDragging() || k->value() == v) return;
        QSignalBlocker blk(k);
        k->setValue(v);
    };
    auto setBtn = [](QPushButton* b, bool on) {
        if (!b || b->isChecked() == on) return;
        QSignalBlocker blk(b);
        b->setChecked(on);
    };

    setK(m_eqLo,  qRound(p.eq_low.load()  * 10.0f));
    setK(m_eqMid, qRound(p.eq_mid.load()  * 10.0f));
    setK(m_eqHi,  qRound(p.eq_high.load() * 10.0f));
    if (m_gate) setK(m_gate, qRound(p.gate.load() * 10.0f));
    if (m_comp) setK(m_comp, qRound(p.comp.load() * 10.0f));
    if (m_aud)  setK(m_aud,  qRound(p.audibility.load() * 10.0f));

    if (!m_pan->isDragging()) {
        const int px = qRound(p.pan_x.load() * 100.0f);
        if (m_pan->xValue() != px || m_pan->yValue() != 0) {
            QSignalBlocker blk(m_pan);
            m_pan->setValues(px, 0);
        }
    }
    if (!m_fader->isDragging()) {
        const int fv = dbSlider(p.gain_db.load());
        if (m_fader->value() != fv) {
            QSignalBlocker blk(m_fader);
            m_fader->setValue(fv);
        }
    }
    setBtn(m_mono, p.mono.load() != 0);
    setBtn(m_solo, p.solo.load() != 0);
    setBtn(m_mute, p.mute.load() != 0);
    setBtn(m_eqBtn, p.eq.on.load() != 0);
    setBtn(m_fxBtn, p.fx.on.load() != 0);
    for (int b = 0; b < m_busBtns.size(); ++b) setBtn(m_busBtns[b], p.bus_on[b].load() != 0);

    if (m_send) {
        const int sb = m_shm->stream.bus.load(std::memory_order_relaxed);
        const bool have = sb >= 0 && sb < kPhysBuses;
        const bool pre = have && m_shm->bus[sb].prefader.load() != 0;
        const bool routed = have && p.bus_on[sb].load() != 0;
        const QString bus = have ? QString(kBusLabel[sb]) : QString();
        const QString name = labelFor(m_shm, true, m_index, kStripTitle[m_index]);

        m_sendLocked = !(have && routed);
        m_sendWhy =
            !have ? QString("No stream bus is set up yet. Engine \u25B8 Discord stream\u2026 sets one up.")
          : m_index == kAuxStrip
                  ? QString("AUX is your callers' voices: it never goes to the stream, or they "
                            "would hear themselves.")
          : QString("%1 does not go to the stream bus, so it has no stream level. Turn on its "
                    "%2 button if viewers should hear it.").arg(name, bus);

        if (have && !m_send->isDragging()) {
            const float db = pre ? p.send_db[sb].load() : p.gain_db.load();
            const int sv = int(std::lround(db * 10.0f));
            if (m_send->value() != sv) {
                QSignalBlocker quiet(m_send);
                m_send->setValue(sv);
            }
        }
        const int tidx = themeIndex();
        if (tidx != m_sendAccentTheme || sb != m_sendAccentBus || m_sendLocked != m_sendAccentLocked) {
            m_sendAccentTheme = tidx;
            m_sendAccentBus = sb;
            m_sendAccentLocked = m_sendLocked;
            m_send->setAccent(m_sendLocked ? theme().textDim : busChipColour(theme(), sb));
        }
        const QString tip =
            m_sendLocked ? m_sendWhy
          : !pre ? QString("What viewers hear from this strip. %1 follows the faders right now; "
                           "turning this gives the stream its own levels (%1 goes pre-fader), "
                           "and the fader then only sets what you hear.").arg(bus)
                 : QString("What viewers hear from this strip, on %1. The fader only sets "
                           "what you hear.\nDouble-click: back to 0 dB.").arg(bus);
        if (m_send->toolTip() != tip) m_send->setToolTip(tip);
    }

    const QString gainTxt = QString::asprintf("%+.1f dB", p.gain_db.load());
    if (m_gainLbl->text() != gainTxt) m_gainLbl->setText(gainTxt);
    const QString hdrTxt = labelFor(m_shm, true, m_index, kStripTitle[m_index]);
    if (m_header->text() != hdrTxt) m_header->setText(hdrTxt);
}

bool StripWidget::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_gainLbl && e->type() == QEvent::MouseButtonDblClick) {
        auto* me = static_cast<QMouseEvent*>(e);
        if (me->button() == Qt::LeftButton && m_fader) {
            m_fader->setValue(0);
            return true;
        }
    }
    if (o == m_send && m_sendLocked) {
        switch (e->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::Wheel:
        case QEvent::KeyPress:
            emit statusMessage(m_sendWhy);
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(o, e);
}

void StripWidget::refreshMeters()
{
    float v[kChan];
    for (int c = 0; c < kChan; ++c)
        v[c] = m_shm->meters.strip_post[m_index][c].load(std::memory_order_relaxed);
    m_meter->setLevels(v, kChan);
    m_meter->setClipped(m_shm->meters.strip_clip[m_index].load(std::memory_order_relaxed) != 0);

    if (m_gateGr)
        m_gateGr->setAmount(1.0f - m_shm->meters.strip_gate_gain[m_index].load(std::memory_order_relaxed));
    if (m_compGr)
        m_compGr->setAmount(-m_shm->meters.strip_comp_gr[m_index].load(std::memory_order_relaxed) / 20.0f);
    if (m_duckGr)
        m_duckGr->setAmount(-m_shm->meters.strip_duck_gr[m_index].load(std::memory_order_relaxed) / 20.0f);
}
