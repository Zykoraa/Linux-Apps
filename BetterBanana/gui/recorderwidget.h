// betterbanana GUI - tape deck recorder/player bar widget.
#pragma once

#include "../common/protocol.h"
#include "knob.h"
#include "widgets.h"

#include <QElapsedTimer>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;

class RecorderWidget : public QWidget {
    Q_OBJECT
public:
    explicit RecorderWidget(bb::Shared* shm, QWidget* parent = nullptr);
    void refresh();

private:
    void sendCmd(int cmd);
    void writePaths();

    bb::Shared* m_shm;
    QLineEdit*   m_recPath  = nullptr;
    QLineEdit*   m_playPath = nullptr;
    QComboBox*   m_srcBus   = nullptr;
    QPushButton* m_rec      = nullptr;
    QPushButton* m_play     = nullptr;
    QPushButton* m_loop     = nullptr;
    QLabel*      m_status   = nullptr;
    QLabel*      m_time     = nullptr;
    QProgressBar* m_progress = nullptr;
    LevelMeter*  m_meter    = nullptr;
    QElapsedTimer m_pulse;
    Knob*        m_gain     = nullptr;
    QVector<QPushButton*> m_busBtns;
};
