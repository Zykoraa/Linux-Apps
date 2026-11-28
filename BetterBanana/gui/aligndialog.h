// betterbanana GUI - Time alignment bar cell and dialog.
#pragma once

#include "../common/protocol.h"
#include "dialogbits.h"

#include <QDialog>
#include <QString>
#include <QWidget>

class QCheckBox;
class QCloseEvent;
class QDoubleSpinBox;
class QFrame;
class QHideEvent;
class QLabel;
class QPushButton;
class QShowEvent;
class QTimer;

class AlignBarCell : public QWidget {
public:
    explicit AlignBarCell(QWidget* parent = nullptr);

    void setScale(float fullMs, float targetMs);
    void setValues(float latencyMs, float delayMs, bool included);

protected:
    void paintEvent(QPaintEvent*) override;

private:
    float m_full = 300.0f, m_target = -1.0f;
    float m_lat = -1.0f, m_delay = 0.0f;
    bool  m_inc = true;
};

class AlignDialog : public QDialog {
    Q_OBJECT
public:
    explicit AlignDialog(bb::Shared* shm, QWidget* parent = nullptr);
    ~AlignDialog() override;

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void closeEvent(QCloseEvent*) override;

private slots:
    void refresh();

private:
    void alignOutputs();
    void undoOrClear();
    bool undoAvailable() const;
    void setClickRunning(bool on);
    void rememberAlignment();
    void forgetAlignment();
    int  driftedBus() const;

    bb::Shared* m_shm;
    struct Row {
        QLabel* dev = nullptr;
        QLabel* kind = nullptr;
        QLabel* lat = nullptr;
        QDoubleSpinBox* delay = nullptr;
        QLabel* arrive = nullptr;
        AlignBarCell* bar = nullptr;
        QCheckBox* inc = nullptr;
        QString    lastDev;
        QString    node;
        bool       bt = false;
    };
    Row m_in [bb::kHwStrips];
    Row m_out[bb::kPhysBuses];

    QFrame*  m_verdict = nullptr;
    QLabel*  m_verdictText = nullptr;
    QLabel*  m_verdictSub = nullptr;
    QFrame*  m_driftOffer = nullptr;
    QLabel*  m_driftText = nullptr;
    QLabel*  m_scaleCap = nullptr;
    QLabel*  m_costText = nullptr;
    QLabel*  m_clickHint = nullptr;
    QPushButton* m_clickBtn = nullptr;
    QPushButton* m_alignBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
    bbdlg::StatusStrip m_status;
    float m_beforeAlign[bb::kPhysBuses] = {};
    float m_afterAlign [bb::kPhysBuses] = {};
    bool  m_haveUndo = false;
    QTimer* m_timer = nullptr;
    QTimer* m_clickStop = nullptr;
    bool    m_clicking = false;
};
