// betterbanana GUI - input strip widget (hardware or virtual).
#pragma once

#include "../common/protocol.h"
#include "knob.h"
#include "widgets.h"

#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QComboBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QSpacerItem;
class QVBoxLayout;

// One input strip: 3 hardware, then VAIO, AUX, VAIO3.
class StripWidget : public QWidget {
    Q_OBJECT
public:
    StripWidget(bb::Shared* shm, int index, bool hardware, const QString& title,
                QWidget* parent = nullptr);

    void refreshMeters();
    void setDeviceList(const QStringList& ids, const QStringList& labels);
    void setDeviceValue(const QString& id);
    QString deviceValue() const;
    void pullFromShm();
    // True when the assigned device is named by the state but not present.
    bool deviceMissing() const { return m_missing; }
    // Card state: something else is soloed; the engine has stopped; the strip
    // has a device named but nothing attached to it.
    void setDimmed(bool d);
    void setLive(bool live);
    void setAttached(bool a);
    void setTravel(int px);
    void setDspVisible(bool on);
    bool isDspVisible() const;
    bool isHardware() const { return m_hardware; }
    int  meterTop() const;
    int  leadPad() const;
    void setLeadPad(int px);
    void refreshBusTips(const QStringList& names);

signals:
    void routingChanged(int hwIndex, const QString& nodeName);
    void eqEditRequested(int stripIndex);
    void fxEditRequested(int stripIndex);
    void statusMessage(const QString& text);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    Knob* addKnob(QGridLayout* g, int col, const QString& name,
                  int lo, int hi, int def, bool bipolar);
    void deviceMenu(const QPoint& pos);

    bb::Shared* m_shm;
    int   m_index;
    bool  m_hardware;
    // The STREAM knob takes no input while this strip has no stream level at
    // all (no stream bus, or not routed to it), and says why when touched.
    bool    m_sendLocked = true;
    QString m_sendWhy;
    int     m_sendAccentTheme = -1;
    int     m_sendAccentBus = -2;
    bool    m_sendAccentLocked = false;

    bool  m_missing = false;
    bool  m_dimmed = false;
    bool  m_attached = true;

    QComboBox*   m_device = nullptr;
    QWidget*     m_dspPanel = nullptr;
    QPushButton* m_eqBtn  = nullptr;
    QPushButton* m_eqEdit = nullptr;
    QPushButton* m_fxBtn  = nullptr;
    QPushButton* m_fxEdit = nullptr;
    Knob*        m_gate   = nullptr;
    Knob*        m_comp   = nullptr;
    Knob*        m_aud    = nullptr;
    Knob*        m_eqLo   = nullptr;
    Knob*        m_eqMid  = nullptr;
    Knob*        m_eqHi   = nullptr;
    XYPad*       m_pan    = nullptr;
    Knob*        m_send   = nullptr;   // what the stream bus takes, pre-fader
    QPushButton* m_mono   = nullptr;
    QPushButton* m_solo   = nullptr;
    QPushButton* m_mute   = nullptr;
    Fader*       m_fader  = nullptr;
    QLabel*      m_gainLbl = nullptr;
    LevelMeter*   m_meter  = nullptr;
    QLabel*       m_header = nullptr;
    ReductionBar* m_gateGr = nullptr;
    ReductionBar* m_compGr = nullptr;
    ReductionBar* m_duckGr = nullptr;
    QVector<QPushButton*> m_busBtns;
    QSpacerItem* m_lead = nullptr;
    QVBoxLayout* m_root = nullptr;
};
