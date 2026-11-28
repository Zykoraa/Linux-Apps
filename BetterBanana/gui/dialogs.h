// betterbanana GUI - VBAN, Ducker, Discord Stream, and Applications dialogs.
#pragma once

#include "../common/protocol.h"
#include "knob.h"
#include "pactl.h"

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QHideEvent;
class QLabel;
class QLineEdit;
class QPushButton;
class QShowEvent;
class QSpinBox;
class QTimer;
class QVBoxLayout;

// 8 in / 8 out VBAN streams.
class VbanDialog : public QDialog {
    Q_OBJECT
public:
    explicit VbanDialog(bb::Shared* shm, QWidget* parent = nullptr);

protected:
    void reject() override;

private:
    void apply();
    bool revert();

    bb::Shared* m_shm;
    bb::VbanOutCfg m_out0[bb::kVbanStreams];
    bb::VbanInCfg  m_in0 [bb::kVbanStreams];
    struct OutRow { QCheckBox* on; QLineEdit* name; QLineEdit* host; QSpinBox* port; QComboBox* bus; };
    struct InRow  { QCheckBox* on; QLineEdit* name; QSpinBox* port; };
    OutRow m_out[bb::kVbanStreams];
    InRow  m_in [bb::kVbanStreams];
};

// Sidechain ducker: key strips pull down every strip that has a duck depth.
class DuckDialog : public QDialog {
    Q_OBJECT
public:
    explicit DuckDialog(bb::Shared* shm, QWidget* parent = nullptr);

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;

private slots:
    void refresh();

private:
    bb::Shared* m_shm;
    QPushButton* m_on = nullptr;
    QLabel*      m_env = nullptr;
    QTimer*      m_timer = nullptr;
};

// Discord screen sharing dialog.
class StreamDialog : public QDialog {
    Q_OBJECT
public:
    explicit StreamDialog(bb::Shared* shm, QWidget* parent = nullptr);

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;

private slots:
    void refresh();
    void runSetup();

private:
    bb::Shared*  m_shm;
    QLabel*      m_bus = nullptr;
    QLabel*      m_sink = nullptr;
    QLabel*      m_discord = nullptr;
    QLabel*      m_warn = nullptr;
    QLabel*      m_plan = nullptr;
    QPushButton* m_setup = nullptr;
    QCheckBox*   m_setupAl = nullptr;
    QCheckBox*   m_pre = nullptr;
    QCheckBox*   m_al = nullptr;
    Knob*        m_alTarget = nullptr;
    QLabel*      m_alNow = nullptr;
    QComboBox*   m_guard = nullptr;
    QTimer*      m_timer = nullptr;
};

// Per-application routing dialog.
class AppsDialog : public QDialog {
    Q_OBJECT
public:
    explicit AppsDialog(QWidget* parent = nullptr);

protected:
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void closeEvent(QCloseEvent*) override;

private slots:
    void refresh();

private:
    struct Row {
        int          index = -1;
        bool         playback = true;
        QString      app;
        QLabel*      name = nullptr;
        QComboBox*   target = nullptr;
        QString      extra;
        QPushButton* forget = nullptr;
        QWidget*     holder = nullptr;
    };
    void rebuild(bool playback, const QVector<StreamInfo>& streams,
                 const QStringList& devIds, const QStringList& devLabels);
    void rebuildRemembered(const QVector<StreamInfo>& playStreams,
                           const QVector<StreamInfo>& capStreams);

    QVBoxLayout* m_playLay = nullptr;
    QVBoxLayout* m_capLay  = nullptr;
    QVBoxLayout* m_memLay  = nullptr;
    QLabel* m_playEmpty = nullptr;
    QLabel* m_capEmpty  = nullptr;
    QLabel* m_memEmpty  = nullptr;
    QVector<Row> m_rows;
    QVector<QWidget*> m_memRows;
    QStringList m_memShown;
    QVector<StreamInfo> m_lastPlay;
    QVector<StreamInfo> m_lastCap;
    uint32_t m_refreshRound = 0;
    bool     m_refreshBusy = false;
    QTimer*  m_timer = nullptr;
};
