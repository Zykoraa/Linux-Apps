// betterbanana GUI - output bus card widget (A1..A3, B1, B2).
#pragma once

#include "../common/protocol.h"
#include "../common/eqprofile.h"
#include "knob.h"
#include "widgets.h"

#include <QString>
#include <QStringList>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QSpacerItem;
class QVBoxLayout;

// One output bus: A1..A3 drive hardware, B1/B2 are virtual sources.
class BusWidget : public QWidget {
    Q_OBJECT
public:
    BusWidget(bb::Shared* shm, int index, bool hardware, const QString& title,
              QWidget* parent = nullptr);

    void refreshMeters();
    void setDeviceList(const QStringList& ids, const QStringList& labels);
    void setDeviceValue(const QString& id);
    QString deviceValue() const;
    void pullFromShm();
    bool deviceMissing() const { return m_missing; }
    void setLive(bool live);
    int  meterTop() const;
    int  leadPad() const;
    void setLeadPad(int px);
    void setTravel(int px);

signals:
    void routingChanged(int busIndex, const QString& nodeName);
    void eqEditRequested(int busIndex);
    void statusMessage(const QString& text);

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    bb::Shared* m_shm;
    int   m_index;
    bool  m_hardware;
    bool  m_missing = false;

    bb::EqProfile m_lastThumbProf;
    bool          m_lastThumbOn = false;
    int           m_lastThumbN = -1;
    bool          m_thumbValid = false;
    int           m_lastLufsI10 = -9998;

    QComboBox*   m_device = nullptr;
    QComboBox*   m_mode   = nullptr;   // A buses only; B1/B2 are always stereo
    QPushButton* m_eq     = nullptr;
    QPushButton* m_eqEdit = nullptr;
    QPushButton* m_mono   = nullptr;
    QPushButton* m_mute   = nullptr;
    Fader*       m_fader  = nullptr;
    QLabel*      m_gainLbl = nullptr;
    QLabel*      m_lufs   = nullptr;   // short-term loudness, integrated in the tip
    QLabel*      m_streamTag = nullptr; // "STREAM · PRE · AL +3" on the stream bus
    LevelMeter*  m_meter  = nullptr;
    QLabel*      m_header = nullptr;
    EqThumb*     m_thumb  = nullptr;
    QSpacerItem* m_lead = nullptr;
    QVBoxLayout* m_root = nullptr;
};
