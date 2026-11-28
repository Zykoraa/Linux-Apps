// betterbanana GUI - macro, preset, routing & live-meter editor for the LV2 vocal chain.
#pragma once

#include "dialogbits.h"

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;
class Knob;

struct VocalPresetEntry {
    QString name;
    QString desc;
    QJsonObject values;
    bool builtin = true;
};

class VocalDialog : public QDialog {
    Q_OBJECT
public:
    explicit VocalDialog(QWidget* parent = nullptr);

    static QStringList presetNames();
    static QString readSavedPresetName();
    static void readSavedPresetNameAsync(QObject* ctx, std::function<void(const QString&)> done);
    static void readPresetsAndStateAsync(QObject* ctx,
                                         std::function<void(const QStringList& names, const QString& active)> done);
    static bool sendPreset(const QString& name, QString* err = nullptr);
    static void sendPresetAsync(const QString& name, QObject* ctx,
                                std::function<void(bool ok, const QString& err)> done);

signals:
    void presetChanged(const QString& name);
    void presetsUpdated();
    void openAdvancedRackRequested();

private:
    Knob* addKnob(class QGridLayout* g, int row, int col, const QString& cap,
                  int lo, int hi, int def, const QString& tip,
                  bool bipolar = false, const QString& suffix = "%",
                  double scale = 1.0, int decimals = 0);
    void loadCurrentState();
    void applyPreset(const QString& name);
    void applyStateToUi(const QString& preset, const QJsonObject& vals,
                        const QString& channel = QString(), bool bypass = false);
    void refreshPresetsFromArray(const QJsonArray& arr, const QString& selectName);
    void rebuildPresetCombo(const QString& selectName);
    void updatePresetButtons();
    void saveCustomPreset();
    void deleteCustomPreset();
    QJsonObject collectValues() const;
    void pushValues();
    void startPresetRequest(const QString& name);
    void startPushRequest();
    void dispatchNextRequest();
    void updateDesc(const QString& preset);
    void updateTuneUi();
    void pollMeters();

    bool m_updating = false;
    bool m_reqInFlight = false;
    bool m_hasPendingPush = false;
    bool m_meterInFlight = false;
    bool m_daemonOnline = false;
    bool m_bypass = false;
    int  m_lastTune = 80;
    QString m_pendingPreset;

    QVector<VocalPresetEntry> m_presets;
    QComboBox*   m_preset        = nullptr;
    QPushButton* m_savePresetBtn = nullptr;
    QPushButton* m_delPresetBtn  = nullptr;
    QComboBox*   m_channel       = nullptr;
    QPushButton* m_bypassBtn     = nullptr;
    QLabel*      m_desc          = nullptr;
    QComboBox*   m_scale         = nullptr;
    QPushButton* m_tuneToggleBtn = nullptr;
    QLabel*      m_scaleHint     = nullptr;
    QWidget*     m_meterWidget   = nullptr;

    Knob* m_trim     = nullptr;
    Knob* m_gate     = nullptr;
    Knob* m_warmth   = nullptr;
    Knob* m_clarity  = nullptr;
    Knob* m_comp     = nullptr;
    Knob* m_deess    = nullptr;
    Knob* m_reverb   = nullptr;
    Knob* m_room     = nullptr;
    Knob* m_slap     = nullptr;
    Knob* m_tune     = nullptr;
    Knob* m_speed    = nullptr;

    QTimer* m_pushTimer  = nullptr;
    QTimer* m_meterTimer = nullptr;
    bbdlg::StatusStrip m_status;
};
