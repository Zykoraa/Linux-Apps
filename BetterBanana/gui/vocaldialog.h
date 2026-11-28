// betterbanana GUI - simple macro & preset editor for the LV2 vocal chain.
#pragma once

#include "dialogbits.h"

#include <QDialog>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <functional>

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;
class Knob;

class VocalDialog : public QDialog {
    Q_OBJECT
public:
    explicit VocalDialog(QWidget* parent = nullptr);

    static QStringList presetNames();
    static QString readSavedPresetName();
    static void readSavedPresetNameAsync(QObject* ctx, std::function<void(const QString&)> done);
    static bool sendPreset(const QString& name, QString* err = nullptr);
    static void sendPresetAsync(const QString& name, QObject* ctx,
                                std::function<void(bool ok, const QString& err)> done);

signals:
    void presetChanged(const QString& name);
    void openAdvancedRackRequested();

private:
    Knob* addKnob(class QGridLayout* g, int row, int col, const QString& cap,
                  int lo, int hi, int def, const QString& tip);
    void loadCurrentState();
    void applyPreset(const QString& name);
    void applyStateToUi(const QString& preset, const QJsonObject& vals);
    QJsonObject collectValues() const;
    void pushValues();
    void startPresetRequest(const QString& name);
    void startPushRequest();
    void dispatchNextRequest();
    void updateDesc(const QString& preset);

    bool m_updating = false;
    bool m_reqInFlight = false;
    bool m_hasPendingPush = false;
    QString m_pendingPreset;
    QComboBox* m_preset = nullptr;
    QLabel*    m_desc   = nullptr;
    QComboBox* m_scale  = nullptr;

    Knob* m_warmth   = nullptr;
    Knob* m_clarity  = nullptr;
    Knob* m_comp     = nullptr;
    Knob* m_deess    = nullptr;
    Knob* m_reverb   = nullptr;
    Knob* m_room     = nullptr;
    Knob* m_slap     = nullptr;
    Knob* m_tune     = nullptr;
    Knob* m_speed    = nullptr;

    QTimer* m_pushTimer = nullptr;
    bbdlg::StatusStrip m_status;
};
