// betterbanana GUI - PipeWire/PulseAudio (pactl) & systemd helper utilities.
#pragma once

#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>
#include <sys/types.h>

class QObject;

struct DevEntry {
    QString id;
    QString label;
    bool captureOnly = false;
    bool appCapture = false;
};

// One playback or capture stream belonging to an application.
struct StreamInfo {
    int     index = -1;
    QString app;        // application.name - the key auto-routing rules use
    QString label;      // what the user sees
    QString target;     // node.name it is currently attached to
    // What the application itself asked for. When this disagrees with `target`,
    // WirePlumber is replaying a saved choice over the top of the application's
    // own request.
    QString wanted;
};

inline constexpr const char* kEngineUnit = "betterbanana-engine.service";

QString pactlRun(const QStringList& args);
void pactlAsync(const QStringList& args, QObject* ctx,
                std::function<void(const QString&)> done, int timeoutMs = 3000);

QString runProc(const QString& prog, const QStringList& args,
                int* code = nullptr, int msec = 4000);
void runProcAsync(const QString& prog, const QStringList& args, QObject* ctx,
                  std::function<void(int exitCode, const QString& stdoutText, const QString& stderrText)> done,
                  int timeoutMs = 4000);

QVector<DevEntry> parseDevices(const QString& json, bool own);
QVector<DevEntry> listDevices(bool sinks, bool own);
QVector<DevEntry> promote(QVector<DevEntry> in, const QStringList& first);

void parseTargets(const QString& json, bool playback,
                  QStringList& ids, QStringList& labels);
void listTargets(bool playback, QStringList& ids, QStringList& labels);

QVector<StreamInfo> parseStreams(const QString& js, const QString& shortList, bool playback);
QVector<StreamInfo> listStreams(bool playback);

QString ruleFor(const QString& app, bool playback);
void setRule(const QString& app, bool playback, const QString& target);
QVector<QPair<QString, bool>> allRules();

bool engineUnitInstalled();
bool engineAutostart();
void setEngineAutostart(bool on);
bool engineUnitActive();
QString engineBinary();
bool pidAlive(pid_t p);
QString guiAutostartPath();
bool guiAutostart();
void setGuiAutostart(bool on);
