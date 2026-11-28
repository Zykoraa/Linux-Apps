#include "../common/protocol.h"
#include "pactl.h"
#include "approute.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <csignal>
#include <memory>

using namespace bb;

QString pactlRun(const QStringList& args)
{
    QProcess p;
    p.start("pactl", args);
    if (!p.waitForFinished(3000)) return QString();
    return QString::fromUtf8(p.readAllStandardOutput());
}

void pactlAsync(const QStringList& args, QObject* ctx,
                std::function<void(const QString&)> done, int timeoutMs)
{
    runProcAsync("pactl", args, ctx,
                 [cb = std::move(done)](int code, const QString& out, const QString&) {
        if (cb) cb(code == 0 || !out.isEmpty() ? out : QString());
    }, timeoutMs);
}

QString runProc(const QString& prog, const QStringList& args, int* code, int msec)
{
    QProcess p;
    p.start(prog, args);
    if (!p.waitForFinished(msec)) {
        if (code) *code = -1;
        return QString();
    }
    if (code) *code = p.exitCode();
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

void runProcAsync(const QString& prog, const QStringList& args, QObject* ctx,
                  std::function<void(int, const QString&, const QString&)> done, int timeoutMs)
{
    using Fn = std::function<void(int, const QString&, const QString&)>;
    auto cb = std::make_shared<Fn>(std::move(done));
    auto* p = new QProcess(ctx);
    auto fire = [p, cb](int code, const QString& out, const QString& err) {
        if (!*cb) return;
        Fn call = std::move(*cb);
        *cb = nullptr;
        call(code, out, err);
        p->deleteLater();
    };
    QObject::connect(p, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), ctx,
                     [p, fire](int code, QProcess::ExitStatus st) {
        fire(st == QProcess::NormalExit ? code : -1,
             QString::fromUtf8(p->readAllStandardOutput()),
             QString::fromUtf8(p->readAllStandardError()));
    });
    QObject::connect(p, &QProcess::errorOccurred, ctx, [p, fire](QProcess::ProcessError) {
        fire(-1, QString(), p->errorString());
    });
    if (timeoutMs > 0) {
        QTimer::singleShot(timeoutMs, p, [p, fire] {
            if (p->state() != QProcess::NotRunning) p->kill();
            fire(-1, QString(), QStringLiteral("timed out"));
        });
    }
    p->start(prog, args);
}

QVector<DevEntry> parseDevices(const QString& json, bool own)
{
    QVector<DevEntry> v;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray()) return v;
    for (const QJsonValue& val : doc.array()) {
        const QJsonObject o = val.toObject();
        const QString id = o.value("properties").toObject().value("node.name").toString();
        if (id.isEmpty()) continue;
        QString label = o.value("description").toString();
        if (label.isEmpty()) label = id;
        if (label.startsWith("Monitor of ")) continue;
        const bool ours = id.startsWith("bb_");
        const bool vbanIn = id.startsWith("bb_vban_in_");
        if (ours && !own && !vbanIn) continue;
        const bool captureOnly =
            o.value("properties").toObject().value("betterbanana.capture-only").toString() == "true"
            || id == QLatin1String(kStreamSinkName);
        v.append({ id, label, captureOnly, isAppCaptureSink(o.value("properties").toObject()) });
    }
    return v;
}

QVector<DevEntry> listDevices(bool sinks, bool own)
{
    return parseDevices(pactlRun({ "-f", "json", "list", sinks ? "sinks" : "sources" }), own);
}

QVector<DevEntry> promote(QVector<DevEntry> in, const QStringList& first)
{
    QVector<DevEntry> out;
    for (const QString& id : first)
        for (const DevEntry& d : in) if (d.id == id) { out.append(d); break; }
    for (const DevEntry& d : in)
        if (!first.contains(d.id)) out.append(d);
    return out;
}

void parseTargets(const QString& json, bool playback,
                  QStringList& ids, QStringList& labels)
{
    const QStringList prefer = playback
        ? QStringList{ "bb_vaio", "bb_aux", "bb_vaio3", "bb_cable1", "bb_cable2", "bb_cable3" }
        : QStringList{ "bb_b1", "bb_b2" };
    for (const DevEntry& d : promote(parseDevices(json, true), prefer)) {
        if (playback && d.captureOnly) continue;
        ids << d.id;
        labels << (prefer.contains(d.id) ? ("\u2192 " + d.label) : d.label);
    }
}

void listTargets(bool playback, QStringList& ids, QStringList& labels)
{
    parseTargets(pactlRun({ "-f", "json", "list", playback ? "sinks" : "sources" }),
                 playback, ids, labels);
}

QVector<StreamInfo> parseStreams(const QString& js, const QString& shortList, bool playback)
{
    QVector<StreamInfo> v;
    const QJsonDocument doc = QJsonDocument::fromJson(js.toUtf8());
    if (!doc.isArray()) return v;

    QMap<int, QString> byId;
    for (const QString& ln : shortList.split('\n', Qt::SkipEmptyParts)) {
        const QStringList f = ln.split('\t');
        if (f.size() >= 2) byId[f.at(0).toInt()] = f.at(1);
    }

    for (const QJsonValue& val : doc.array()) {
        const QJsonObject o = val.toObject();
        const QJsonObject props = o.value("properties").toObject();
        const QString app = props.value("application.name").toString();
        const QString node = props.value("node.name").toString();
        if (app == "BetterBanana" || node.startsWith("bb_")) continue;

        StreamInfo si;
        si.index = o.value("index").toInt(-1);
        si.app = app.isEmpty()
                   ? props.value("application.process.binary").toString()
                   : app;
        if (si.app.isEmpty()) si.app = node;
        const QString media = props.value("media.name").toString();
        si.label = si.app;
        if (!media.isEmpty() && media != si.app) si.label += "  \u2014  " + media;
        si.target = byId.value(o.value(playback ? "sink" : "source").toInt(-1));
        si.wanted = props.value("target.object").toString();
        v.append(si);
    }
    return v;
}

QVector<StreamInfo> listStreams(bool playback)
{
    return parseStreams(pactlRun({ "-f", "json", "list",
                                   playback ? "sink-inputs" : "source-outputs" }),
                        pactlRun({ "list", "short", playback ? "sinks" : "sources" }),
                        playback);
}

QString ruleFor(const QString& app, bool playback)
{
    QSettings st("betterbanana", "gui");
    return st.value(QString("approutes/%1/%2").arg(playback ? "play" : "cap", app)).toString();
}

void setRule(const QString& app, bool playback, const QString& target)
{
    QSettings st("betterbanana", "gui");
    const QString key = QString("approutes/%1/%2").arg(playback ? "play" : "cap", app);
    if (target.isEmpty()) st.remove(key); else st.setValue(key, target);
}

QVector<QPair<QString, bool>> allRules()
{
    QVector<QPair<QString, bool>> v;
    QSettings st("betterbanana", "gui");
    for (bool pb : { true, false }) {
        st.beginGroup(QString("approutes/%1").arg(pb ? "play" : "cap"));
        for (const QString& k : st.childKeys()) v.append({ k, pb });
        st.endGroup();
    }
    return v;
}

bool engineUnitInstalled()
{
    const QString s = runProc("systemctl", { "--user", "is-enabled", kEngineUnit });
    return !s.isEmpty() && s != "not-found";
}

bool engineAutostart()
{
    return runProc("systemctl", { "--user", "is-enabled", kEngineUnit }) == "enabled";
}

void setEngineAutostart(bool on)
{
    runProc("systemctl", { "--user", on ? "enable" : "disable", kEngineUnit });
}

bool engineUnitActive()
{
    return runProc("systemctl", { "--user", "is-active", kEngineUnit }) == "active";
}

QString engineBinary()
{
    const QString sib = QCoreApplication::applicationDirPath() + "/bb-engine";
    if (QFileInfo(sib).isExecutable()) return sib;
    const QString found = QStandardPaths::findExecutable("bb-engine");
    if (!found.isEmpty()) return found;
    const QString local = QDir::homePath() + "/.local/bin/bb-engine";
    return QFileInfo(local).isExecutable() ? local : QString();
}

bool pidAlive(pid_t p) { return p > 0 && ::kill(p, 0) == 0; }

QString guiAutostartPath()
{
    return QDir::homePath() + "/.config/autostart/betterbanana.desktop";
}

bool guiAutostart() { return QFile::exists(guiAutostartPath()); }

void setGuiAutostart(bool on)
{
    const QString path = guiAutostartPath();
    if (!on) { QFile::remove(path); return; }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    f.write("[Desktop Entry]\n"
            "Type=Application\n"
            "Name=BetterBanana\n"
            "Comment=Virtual audio mixer\n"
            "Exec=bb-gui\n"
            "Icon=betterbanana\n"
            "Terminal=false\n"
            "X-GNOME-Autostart-enabled=true\n");
}
