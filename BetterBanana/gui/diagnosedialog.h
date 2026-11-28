// betterbanana GUI - Diagnostic self-check dialog.
#pragma once

#include "../common/protocol.h"

#include <QDialog>
#include <cstdint>
#include <functional>

class QLabel;
class QVBoxLayout;

class DiagnoseDialog : public QDialog {
    Q_OBJECT
public:
    DiagnoseDialog(bb::Shared* shm, std::function<void()> onRestartEngine,
                   QWidget* parent = nullptr);

public slots:
    void recheck();

private:
    bb::Shared*           m_shm;
    std::function<void()> m_onRestart;
    QVBoxLayout*          m_list = nullptr;
    QLabel*               m_summary = nullptr;
    uint32_t              m_checkRound = 0;
};
