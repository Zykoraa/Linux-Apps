#include "vocaldialog.h"
#include "color.h"
#include "knob.h"
#include "metrics.h"
#include "theme.h"

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocalSocket>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <memory>

namespace {

struct BuiltinPresetDef {
    const char* name;
    const char* desc;
    double trim, gate, warmth, clarity, comp, deess, reverb, room, slap, tune, speed;
    int scale;
};

constexpr BuiltinPresetDef kBuiltinPresets[] = {
    { "Studio Lead",
      "Balanced modern singing \u2014 crisp presence, smooth glue, medium plate.",
      0.0, 25, 45, 55, 55, 50, 38, 45, 35, 0, 45, 0 },
    { "Studio Singing",
      "Polished modern singing \u2014 smooth Auto-Tune, airy sheen, lush stereo plate (pick song key).",
      0.0, 25, 48, 68, 62, 55, 42, 52, 36, 78, 22, 0 },
    { "Close & Warm",
      "Intimate booth tone \u2014 rich low-mid body, cozy tube warmth, tight dark room.",
      0.0, 30, 82, 25, 42, 45, 16, 15, 8, 0, 55, 0 },
    { "Lush Ballad",
      "Wide, airy, emotional \u2014 silky highs and big spacious stereo plate.",
      0.0, 20, 55, 65, 50, 55, 62, 80, 40, 0, 55, 0 },
    { "Crisp Pop",
      "Upfront radio vocal \u2014 tight lows, punchy compression, bright sheen.",
      0.0, 35, 30, 80, 75, 65, 32, 35, 45, 0, 30, 0 },
    { "Clean Dry",
      "Zero reverb or delay \u2014 pure studio EQ, dynamics, and gentle warmth.",
      0.0, 20, 50, 50, 45, 45, 0, 20, 0, 0, 45, 0 },
    { "Tuned Pop",
      "Modern pitch-corrected pop \u2014 crisp tone with tight Auto-Tune lock (pick song key).",
      0.0, 35, 32, 75, 70, 60, 36, 40, 40, 95, 8, 0 },
    { "Broadcast / Talk",
      "Radio / podcast speaking voice \u2014 warm chest, crisp clarity, firm leveling, zero reverb.",
      0.0, 45, 66, 68, 72, 60, 0, 15, 0, 0, 45, 0 },
};

const char* kScales[] = {
    "Chromatic",
    "C Major",  "Db Major", "D Major",  "Eb Major", "E Major",  "F Major",
    "F# Major", "G Major",  "Ab Major", "A Major",  "Bb Major", "B Major",
    "C Minor",  "Db Minor", "D Minor",  "Eb Minor", "E Minor",  "F Minor",
    "F# Minor", "G Minor",  "Ab Minor", "A Minor",  "Bb Minor", "B Minor",
};

QString configDir()
{
    QString cfg = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (cfg.isEmpty()) cfg = QDir::homePath() + "/.config";
    return cfg + "/betterbanana";
}

QString configStatePath()
{
    return configDir() + "/vocal-state.json";
}

QString userPresetsPath()
{
    return configDir() + "/vocal-presets.json";
}

QString daemonSocketPath()
{
    QString run = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!run.isEmpty()) return run + "/betterbanana-vocal.sock";
    QString state = qEnvironmentVariable("XDG_STATE_HOME");
    if (state.isEmpty()) state = QDir::homePath() + "/.local/state";
    const QString dir = state + "/betterbanana/run";
    QDir().mkpath(dir);
    QFile::setPermissions(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return dir + "/betterbanana-vocal.sock";
}

QJsonObject builtinValuesObj(const BuiltinPresetDef& p)
{
    QJsonObject v;
    v["input_trim"] = p.trim;
    v["gate"] = p.gate;
    v["warmth"] = p.warmth;
    v["clarity"] = p.clarity;
    v["compression"] = p.comp;
    v["deesser"] = p.deess;
    v["reverb"] = p.reverb;
    v["room_size"] = p.room;
    v["slapback"] = p.slap;
    v["autotune"] = p.tune;
    v["scale"] = p.scale;
    v["tune_speed"] = p.speed;
    return v;
}

QVector<VocalPresetEntry> builtinPresetList()
{
    QVector<VocalPresetEntry> out;
    out.reserve(int(sizeof(kBuiltinPresets) / sizeof(kBuiltinPresets[0])));
    for (const auto& p : kBuiltinPresets) {
        out.push_back({
            QString::fromUtf8(p.name),
            QString::fromUtf8(p.desc),
            builtinValuesObj(p),
            true,
        });
    }
    return out;
}

bool isBuiltinName(const QString& name)
{
    for (const auto& p : kBuiltinPresets)
        if (name.compare(QLatin1String(p.name), Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

QVector<VocalPresetEntry> loadPresetsOffline()
{
    QVector<VocalPresetEntry> list = builtinPresetList();
    QFile f(userPresetsPath());
    if (!f.open(QIODevice::ReadOnly)) return list;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isArray()) return list;
    for (const QJsonValue& val : doc.array()) {
        if (!val.isObject()) continue;
        const QJsonObject obj = val.toObject();
        const QString name = obj.value("name").toString().trimmed();
        if (name.isEmpty() || name.compare("Custom", Qt::CaseInsensitive) == 0 || isBuiltinName(name))
            continue;
        list.push_back({
            name,
            obj.value("description").toString("Custom user vocal preset."),
            obj.value("values").toObject(),
            false,
        });
    }
    return list;
}

bool writeJsonFile(const QString& path, const QJsonDocument& doc, QString* err = nullptr)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (err) *err = f.errorString();
        return false;
    }
    f.write(doc.toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (err) *err = f.errorString();
        return false;
    }
    return true;
}

bool saveUserPresetsOffline(const QVector<VocalPresetEntry>& presets, QString* err = nullptr)
{
    QJsonArray arr;
    for (const auto& p : presets) {
        if (p.builtin) continue;
        QJsonObject obj;
        obj["name"] = p.name;
        obj["description"] = p.desc;
        QJsonObject vals = p.values;
        vals["input_trim"] = 0.0;
        obj["values"] = vals;
        arr.append(obj);
    }
    return writeJsonFile(userPresetsPath(), QJsonDocument(arr), err);
}

QVector<VocalPresetEntry> parsePresetsArray(const QJsonArray& arr)
{
    QVector<VocalPresetEntry> out;
    for (const QJsonValue& v : arr) {
        if (!v.isObject()) continue;
        const QJsonObject obj = v.toObject();
        const QString name = obj.value("name").toString().trimmed();
        if (name.isEmpty()) continue;
        out.push_back({
            name,
            obj.value("description").toString(),
            obj.value("values").toObject(),
            obj.value("builtin").toBool(isBuiltinName(name)),
        });
    }
    return out.isEmpty() ? loadPresetsOffline() : out;
}

const VocalPresetEntry* findPreset(const QVector<VocalPresetEntry>& list, const QString& name)
{
    for (const auto& p : list)
        if (name.compare(p.name, Qt::CaseInsensitive) == 0)
            return &p;
    return nullptr;
}

QString matchPresetName(const QVector<VocalPresetEntry>& list, const QJsonObject& vals)
{
    auto close = [](double a, double b) { return std::fabs(a - b) < 0.5; };
    for (const auto& p : list) {
        const QJsonObject& pv = p.values;
        if (close(vals.value("gate").toDouble(25.0), pv.value("gate").toDouble(25.0))
            && close(vals.value("warmth").toDouble(), pv.value("warmth").toDouble())
            && close(vals.value("clarity").toDouble(), pv.value("clarity").toDouble())
            && close(vals.value("compression").toDouble(), pv.value("compression").toDouble())
            && close(vals.value("deesser").toDouble(), pv.value("deesser").toDouble())
            && close(vals.value("reverb").toDouble(), pv.value("reverb").toDouble())
            && close(vals.value("room_size").toDouble(), pv.value("room_size").toDouble())
            && close(vals.value("slapback").toDouble(), pv.value("slapback").toDouble())
            && close(vals.value("autotune").toDouble(), pv.value("autotune").toDouble())
            && close(vals.value("tune_speed").toDouble(), pv.value("tune_speed").toDouble())) {
            return p.name;
        }
    }
    return QStringLiteral("Custom");
}

bool sendSocketRequest(const QJsonObject& req, QJsonObject* resp, QString* err)
{
    QLocalSocket sock;
    sock.connectToServer(daemonSocketPath());
    if (!sock.waitForConnected(120)) {
        if (err) *err = sock.errorString();
        return false;
    }
    const QByteArray wire = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    if (sock.write(wire) != wire.size() || !sock.waitForBytesWritten(150)) {
        if (err) *err = sock.errorString();
        return false;
    }
    QByteArray buf;
    while (!buf.contains('\n') && buf.size() < 65536) {
        if (!sock.waitForReadyRead(250)) break;
        buf.append(sock.readAll());
    }
    sock.close();
    const int nl = buf.indexOf('\n');
    const QByteArray line = nl >= 0 ? buf.left(nl) : buf;
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (err) *err = QStringLiteral("Invalid daemon reply");
        return false;
    }
    const QJsonObject obj = doc.object();
    if (resp) *resp = obj;
    if (!obj.value("ok").toBool()) {
        if (err) *err = obj.value("error").toString("Request failed");
        return false;
    }
    return true;
}

void sendSocketRequestAsync(
    const QJsonObject& req, QObject* ctx,
    std::function<void(bool ok, const QJsonObject& resp, const QString& err)> done,
    int timeoutMs = 450)
{
    using Fn = std::function<void(bool, const QJsonObject&, const QString&)>;
    auto cb = std::make_shared<Fn>(std::move(done));
    auto* sock = new QLocalSocket(ctx);
    auto* buf = new QByteArray;
    auto* timer = new QTimer(sock);
    timer->setSingleShot(true);

    auto finish = [sock, buf, timer, cb](bool ok, const QJsonObject& obj, const QString& err) {
        if (!*cb) return;
        Fn call = std::move(*cb);
        *cb = nullptr;
        timer->stop();
        sock->abort();
        delete buf;
        call(ok, obj, err);
        sock->deleteLater();
    };

    const QByteArray wire = QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n';
    QObject::connect(sock, &QLocalSocket::connected, ctx, [sock, wire]() {
        sock->write(wire);
        sock->flush();
    });
    QObject::connect(sock, &QLocalSocket::readyRead, ctx, [sock, buf, finish]() {
        buf->append(sock->readAll());
        const int nl = buf->indexOf('\n');
        if (nl < 0 && buf->size() < 65536) return;
        const QByteArray line = nl >= 0 ? buf->left(nl) : *buf;
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(line, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
            finish(false, {}, QStringLiteral("Invalid daemon reply"));
            return;
        }
        const QJsonObject obj = doc.object();
        if (!obj.value("ok").toBool()) {
            finish(false, obj, obj.value("error").toString("Request failed"));
            return;
        }
        finish(true, obj, QString());
    });
    QObject::connect(sock, &QLocalSocket::errorOccurred, ctx,
                     [sock, finish](QLocalSocket::LocalSocketError) {
        finish(false, {}, sock->errorString());
    });
    QObject::connect(sock, &QLocalSocket::disconnected, ctx, [finish]() {
        finish(false, {}, QStringLiteral("Daemon closed connection"));
    });
    QObject::connect(timer, &QTimer::timeout, ctx, [finish]() {
        finish(false, {}, QStringLiteral("Daemon request timed out"));
    });

    timer->start(timeoutMs);
    sock->connectToServer(daemonSocketPath());
}

QJsonObject readOfflineState()
{
    QFile f(configStatePath());
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject()) {
            const QJsonObject obj = doc.object();
            if (obj.value("values").isObject()) return obj;
        }
    }
    QJsonObject def;
    def["preset"] = QString::fromUtf8(kBuiltinPresets[0].name);
    def["input_channel"] = QStringLiteral("mix");
    def["values"] = builtinValuesObj(kBuiltinPresets[0]);
    return def;
}

bool writeOfflineState(const QJsonObject& state, QString* err = nullptr)
{
    return writeJsonFile(configStatePath(), QJsonDocument(state), err);
}

QLabel* makeCap(const QString& text)
{
    auto* l = new QLabel(text);
    l->setProperty("role", "caption");
    l->setAlignment(Qt::AlignHCenter);
    return l;
}

// Compact horizontal live-meter & pitch-correction bridge (input, 4 GR bars, output, pitch pull).
class VocalMeterWidget : public QWidget {
public:
    explicit VocalMeterWidget(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setFixedHeight(bbui::px(60));
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setOnline(bool online, bool linked, bool bypass, bool atInline, const QString& chanLabel)
    {
        m_online = online;
        m_linked = linked;
        m_bypass = bypass;
        m_atInline = atInline;
        m_chanLabel = chanLabel;
        if (!online) {
            m_inDb = -60.0;
            m_outDb = -60.0;
            m_gateGr = m_deessGr = m_compGr = m_limGr = m_pitchCorr = 0.0;
        }
        update();
    }

    void setMeters(const QJsonObject& m)
    {
        m_inDb = m.value("in_db").toDouble(-60.0);
        m_gateGr = m.value("gate_gr").toDouble(0.0);
        m_deessGr = m.value("deess_gr").toDouble(0.0);
        m_compGr = m.value("comp_gr").toDouble(0.0);
        m_limGr = m.value("lim_gr").toDouble(0.0);
        m_outDb = m.value("out_db").toDouble(-60.0);
        m_pitchCorr = m.value("pitch_corr_cents").toDouble(0.0);
        m_scaleIdx = m.value("scale").toInt(0);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const Theme& t = theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(t.border);
        p.setBrush(t.panel);
        p.drawRoundedRect(r, bbui::px(6), bbui::px(6));

        const int padX = bbui::px(10);
        const int padY = bbui::px(8);
        const int gap = bbui::px(9);
        const int statusW = bbui::px(130);
        const int barAreaW = std::max(120, int(r.width()) - padX * 2 - statusW - gap);
        const int cellW = std::max(38, (barAreaW - gap * 6) / 7);

        struct Cell {
            const char* label;
            double value;
            double lo, hi;
            bool isLevel;
            QColor accent;
        };
        const Cell cells[6] = {
            { "IN",     m_inDb,    -60.0,  0.0, true,  t.meterLow },
            { "GATE",   m_gateGr,    0.0, 24.0, false, t.busA },
            { "DE-ESS", m_deessGr,   0.0, 18.0, false, t.solo },
            { "COMP",   m_compGr,    0.0, 24.0, false, t.meterMid },
            { "LIM",    m_limGr,     0.0, 12.0, false, t.meterPeak },
            { "OUT",    m_outDb,   -60.0,  0.0, true,  t.meterLow },
        };

        QFont capFont = font();
        capFont.setPointSizeF(std::max(7.5, capFont.pointSizeF() - 1.5));
        capFont.setBold(true);
        QFont valFont = font();
        valFont.setPointSizeF(std::max(7.5, valFont.pointSizeF() - 1.5));
        bbui::makeTabular(valFont);

        for (int i = 0; i < 6; ++i) {
            const int x = int(r.left()) + padX + i * (cellW + gap);
            const QRect topRect(x, int(r.top()) + padY, cellW, bbui::px(14));
            const QRectF barRect(x, int(r.top()) + padY + bbui::px(20), cellW, bbui::px(10));

            p.setFont(capFont);
            p.setPen(t.textDim);
            p.drawText(topRect, Qt::AlignLeft | Qt::AlignVCenter, QLatin1String(cells[i].label));

            p.setFont(valFont);
            QString valText;
            if (!m_online) {
                valText = QStringLiteral("--");
            } else if (cells[i].isLevel) {
                valText = cells[i].value <= -59.5
                    ? QStringLiteral("-inf")
                    : QString::number(cells[i].value, 'f', 1);
            } else {
                valText = cells[i].value < 0.1
                    ? QStringLiteral("0.0")
                    : QStringLiteral("-") + QString::number(cells[i].value, 'f', 1);
            }
            p.setPen(m_online ? t.text : t.textDim);
            p.drawText(topRect, Qt::AlignRight | Qt::AlignVCenter, valText);

            p.setPen(Qt::NoPen);
            p.setBrush(t.well);
            p.drawRoundedRect(barRect, bbui::px(3), bbui::px(3));

            if (m_online) {
                double frac = (cells[i].value - cells[i].lo) / (cells[i].hi - cells[i].lo);
                frac = std::clamp(frac, 0.0, 1.0);
                if (frac > 0.01) {
                    QColor fill = cells[i].accent;
                    if (cells[i].isLevel) {
                        if (cells[i].value > -1.5) fill = t.meterPeak;
                        else if (cells[i].value > -6.0) fill = t.meterHigh;
                        else if (cells[i].value > -18.0) fill = t.meterMid;
                        else fill = t.meterLow;
                    }
                    QRectF fillRect = barRect;
                    fillRect.setWidth(barRect.width() * frac);
                    p.setBrush(fill);
                    p.drawRoundedRect(fillRect, bbui::px(3), bbui::px(3));
                }
            }
        }

        // 7th cell: Bipolar pitch correction pull meter (-100c .. +100c)
        {
            const int x = int(r.left()) + padX + 6 * (cellW + gap);
            const QRect topRect(x, int(r.top()) + padY, cellW, bbui::px(14));
            const QRectF barRect(x, int(r.top()) + padY + bbui::px(20), cellW, bbui::px(10));
            const bool active = m_online && m_atInline && !m_bypass;

            p.setFont(capFont);
            p.setPen(active ? t.accent : t.textDim);
            p.drawText(topRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("TUNE"));

            p.setFont(valFont);
            QString valText = !active
                ? QStringLiteral("OFF")
                : (std::fabs(m_pitchCorr) < 0.5
                       ? QStringLiteral("0\u00A2")
                       : QString::asprintf("%+.0f\u00A2", m_pitchCorr));
            p.setPen(active ? t.text : t.textDim);
            p.drawText(topRect, Qt::AlignRight | Qt::AlignVCenter, valText);

            p.setPen(Qt::NoPen);
            p.setBrush(t.well);
            p.drawRoundedRect(barRect, bbui::px(3), bbui::px(3));

            const double midX = barRect.center().x();
            p.setPen(QPen(bbcolor::mix(t.well, t.text, 0.3), 1.0));
            p.drawLine(QPointF(midX, barRect.top() + 1), QPointF(midX, barRect.bottom() - 1));

            if (active && std::fabs(m_pitchCorr) >= 0.5) {
                const double norm = std::clamp(m_pitchCorr / 100.0, -1.0, 1.0);
                const double w = std::fabs(norm) * (barRect.width() * 0.5 - 1.0);
                const QRectF fillRect(norm >= 0 ? midX : midX - w, barRect.top(), w, barRect.height());
                p.setPen(Qt::NoPen);
                p.setBrush(std::fabs(m_pitchCorr) > 35.0 ? t.eqOn : t.accent);
                p.drawRoundedRect(fillRect, bbui::px(2), bbui::px(2));
            }
        }

        // Right-hand status badges
        const int sx = int(r.right()) - padX - statusW;
        const QRect sTop(sx, int(r.top()) + padY, statusW, bbui::px(18));
        const QRect sBot(sx, int(r.top()) + padY + bbui::px(24), statusW, bbui::px(18));

        p.setFont(capFont);
        QString topStr = !m_online ? QStringLiteral("DAEMON OFF")
                       : (m_bypass ? QStringLiteral("DRY BYPASS")
                       : (m_linked ? QStringLiteral("LINKED (%1)").arg(m_chanLabel)
                                   : QStringLiteral("UNLINKED")));
        QColor topCol = !m_online ? t.textDim
                      : (m_bypass ? t.mute
                      : (m_linked ? t.meterLow : t.meterHigh));
        p.setPen(topCol);
        p.drawText(sTop, Qt::AlignRight | Qt::AlignVCenter, topStr);

        const int scaleCount = int(sizeof(kScales) / sizeof(kScales[0]));
        const QString scaleName = QString::fromUtf8(kScales[qBound(0, m_scaleIdx, scaleCount - 1)]);
        QString botStr = !m_online ? QStringLiteral("Offline mode")
                       : (m_atInline ? QString("AT: %1").arg(scaleName)
                                     : QStringLiteral("AT: BYPASSED"));
        p.setPen(!m_online ? t.textDim : (m_atInline ? t.accent : t.textDim));
        p.drawText(sBot, Qt::AlignRight | Qt::AlignVCenter, botStr);
    }

private:
    bool    m_online = false;
    bool    m_linked = false;
    bool    m_bypass = false;
    bool    m_atInline = false;
    int     m_scaleIdx = 0;
    QString m_chanLabel = QStringLiteral("Mix");
    double  m_inDb = -60.0;
    double  m_outDb = -60.0;
    double  m_gateGr = 0.0;
    double  m_deessGr = 0.0;
    double  m_compGr = 0.0;
    double  m_limGr = 0.0;
    double  m_pitchCorr = 0.0;
};

} // namespace

QStringList VocalDialog::presetNames()
{
    QStringList names;
    for (const auto& p : loadPresetsOffline()) names << p.name;
    return names;
}

QString VocalDialog::readSavedPresetName()
{
    QJsonObject resp;
    if (sendSocketRequest(QJsonObject{{"cmd", "get"}}, &resp, nullptr)) {
        const QString p = resp.value("state").toObject().value("preset").toString();
        if (!p.isEmpty()) return p;
    }
    return readOfflineState().value("preset").toString(QString::fromUtf8(kBuiltinPresets[0].name));
}

void VocalDialog::readSavedPresetNameAsync(QObject* ctx, std::function<void(const QString&)> done)
{
    sendSocketRequestAsync(QJsonObject{{"cmd", "get"}}, ctx,
                           [cb = std::move(done)](bool ok, const QJsonObject& resp, const QString&) {
        QString name;
        if (ok) name = resp.value("state").toObject().value("preset").toString();
        if (name.isEmpty())
            name = readOfflineState().value("preset").toString(QString::fromUtf8(kBuiltinPresets[0].name));
        if (cb) cb(name);
    });
}

void VocalDialog::readPresetsAndStateAsync(
    QObject* ctx, std::function<void(const QStringList& names, const QString& active)> done)
{
    sendSocketRequestAsync(QJsonObject{{"cmd", "get"}}, ctx,
                           [cb = std::move(done)](bool ok, const QJsonObject& resp, const QString&) {
        QStringList names;
        QString active;
        if (ok) {
            const auto list = parsePresetsArray(resp.value("presets").toArray());
            for (const auto& p : list) names << p.name;
            active = resp.value("state").toObject().value("preset").toString();
        }
        if (names.isEmpty()) {
            names = presetNames();
        }
        if (active.isEmpty()) {
            active = readOfflineState().value("preset").toString(QString::fromUtf8(kBuiltinPresets[0].name));
        }
        if (cb) cb(names, active);
    });
}

bool VocalDialog::sendPreset(const QString& name, QString* err)
{
    const auto list = loadPresetsOffline();
    const VocalPresetEntry* p = findPreset(list, name);
    if (!p) {
        if (err) *err = QStringLiteral("Unknown preset");
        return false;
    }
    QJsonObject resp;
    QString sockErr;
    if (sendSocketRequest(QJsonObject{{"cmd", "preset"}, {"name", p->name}}, &resp, &sockErr)) {
        return true;
    }
    QJsonObject st = readOfflineState();
    const QJsonObject oldVals = st.value("values").toObject();
    const double trim = oldVals.value("input_trim").toDouble(0.0);
    const int scale = oldVals.value("scale").toInt(0);
    QJsonObject vals = p->values;
    vals["input_trim"] = trim;
    vals["scale"] = scale;
    st["preset"] = p->name;
    st["values"] = vals;
    return writeOfflineState(st, err);
}

void VocalDialog::sendPresetAsync(const QString& name, QObject* ctx,
                                  std::function<void(bool, const QString&)> done)
{
    const auto list = loadPresetsOffline();
    const VocalPresetEntry* p = findPreset(list, name);
    if (!p) {
        if (done) done(false, QStringLiteral("Unknown preset"));
        return;
    }
    const VocalPresetEntry def = *p;
    sendSocketRequestAsync(QJsonObject{{"cmd", "preset"}, {"name", def.name}},
                           ctx,
                           [def, cb = std::move(done)](bool ok, const QJsonObject&, const QString&) {
        if (ok) {
            if (cb) cb(true, QString());
            return;
        }
        QJsonObject st = readOfflineState();
        const QJsonObject oldVals = st.value("values").toObject();
        const double trim = oldVals.value("input_trim").toDouble(0.0);
        const int scale = oldVals.value("scale").toInt(0);
        QJsonObject vals = def.values;
        vals["input_trim"] = trim;
        vals["scale"] = scale;
        st["preset"] = def.name;
        st["values"] = vals;
        QString writeErr;
        const bool wrote = writeOfflineState(st, &writeErr);
        if (cb) cb(wrote, writeErr);
    });
}

Knob* VocalDialog::addKnob(QGridLayout* g, int row, int col, const QString& cap,
                           int lo, int hi, int def, const QString& tip,
                           bool bipolar, const QString& suffix,
                           double scale, int decimals)
{
    auto* k = new Knob(lo, hi, def, bipolar, suffix);
    k->setScale(scale);
    k->setDecimals(decimals);
    k->setFixedSize(bbui::px(52), bbui::px(58));
    k->setToolTip(tip);
    g->addWidget(makeCap(cap), row * 2, col);
    g->addWidget(k, row * 2 + 1, col, Qt::AlignHCenter);
    connect(k, &Knob::valueChanged, this, [this] {
        if (m_updating) return;
        if (m_pushTimer) m_pushTimer->start(20);
    });
    return k;
}

VocalDialog::VocalDialog(QWidget* parent)
    : QDialog(parent), m_presets(loadPresetsOffline()), m_status(this)
{
    setWindowTitle("Vocal Chain - Tune");

    auto* root = new QVBoxLayout(this);
    bbdlg::chrome(root);
    root->addWidget(bbdlg::header(
        "Vocal Chain",
        "Real-time LV2 vocal rack on Cable 2 \u2014 presets, input gate, de-essers, compression, space, and live meters."));

    // --- Top bar: Preset + Save/Del + Input channel + Dry Bypass inside studio toolbar ---
    auto* topWrap = new QVBoxLayout;
    topWrap->setSpacing(bbui::gapS());

    auto* topBar = new QFrame;
    topBar->setProperty("role", "toolGroup");
    auto* pbar = new QHBoxLayout(topBar);
    pbar->setContentsMargins(bbui::px(8), bbui::px(6), bbui::px(8), bbui::px(6));
    pbar->setSpacing(bbui::gapS());
    pbar->addWidget(makeCap("PRESET"));

    m_preset = new QComboBox;
    m_preset->setMinimumWidth(bbui::px(165));
    connect(m_preset, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating) return;
        const QString name = m_preset->currentData().toString();
        updatePresetButtons();
        if (name == QLatin1String("Custom")) return;
        applyPreset(name);
    });
    pbar->addWidget(m_preset);

    m_savePresetBtn = new QPushButton("Save...");
    m_savePresetBtn->setToolTip("Save the current knob values as a custom vocal preset");
    connect(m_savePresetBtn, &QPushButton::clicked, this, &VocalDialog::saveCustomPreset);
    pbar->addWidget(m_savePresetBtn);

    m_delPresetBtn = new QPushButton("Del");
    m_delPresetBtn->setToolTip("Delete the selected custom vocal preset");
    connect(m_delPresetBtn, &QPushButton::clicked, this, &VocalDialog::deleteCustomPreset);
    pbar->addWidget(m_delPresetBtn);

    pbar->addSpacing(bbui::gapS());
    pbar->addWidget(makeCap("INPUT"));
    m_channel = new QComboBox;
    m_channel->addItem("Mix (L+R)", QStringLiteral("mix"));
    m_channel->addItem("Ch 1 (L)", QStringLiteral("left"));
    m_channel->addItem("Ch 2 (R)", QStringLiteral("right"));
    m_channel->setToolTip("Pick which capture channel(s) of your audio interface feed VocalChain (use Ch 2 (R) if your mic is on Input 2)");
    connect(m_channel, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating) return;
        const QString ch = m_channel->currentData().toString();
        sendSocketRequestAsync(QJsonObject{{"cmd", "set_channel"}, {"channel", ch}}, this,
                               [this, ch](bool ok, const QJsonObject& resp, const QString& err) {
            if (ok) {
                const QJsonObject st = resp.value("state").toObject();
                m_status.say(QString("Input channel set to %1").arg(m_channel->currentText()), 2500);
                Q_UNUSED(st);
            } else {
                QJsonObject st = readOfflineState();
                st["input_channel"] = ch;
                writeOfflineState(st);
                m_status.say(QString("Saved input channel (%1)").arg(err.isEmpty() ? "offline" : err), 3000);
            }
        });
    });
    pbar->addWidget(m_channel);

    pbar->addStretch(1);

    m_bypassBtn = new QPushButton("Bypass");
    m_bypassBtn->setCheckable(true);
    m_bypassBtn->setProperty("role", "mute");
    m_bypassBtn->setToolTip("Instant dry A/B compare bypass (live when daemon is active)");
    connect(m_bypassBtn, &QPushButton::toggled, this, [this](bool on) {
        if (m_updating) return;
        sendSocketRequestAsync(QJsonObject{{"cmd", "bypass"}, {"enabled", on}}, this,
                               [this, on](bool ok, const QJsonObject& resp, const QString&) {
            if (ok) {
                m_bypass = resp.value("bypass").toBool(on);
                m_bypassBtn->setText(m_bypass ? "Bypass: DRY" : "Bypass");
                m_status.say(m_bypass ? "A/B Bypass active \u2014 monitoring dry mic"
                                      : "Processing active", 2500);
            } else {
                QSignalBlocker b(m_bypassBtn);
                m_bypassBtn->setChecked(false);
                m_bypassBtn->setText("Bypass");
            }
        });
    });
    pbar->addWidget(m_bypassBtn);
    topWrap->addWidget(topBar);

    m_desc = new QLabel;
    m_desc->setProperty("role", "prose");
    m_desc->setWordWrap(true);
    topWrap->addWidget(m_desc);
    root->addLayout(topWrap);

    // --- Live meters ---
    auto* meterStrip = new VocalMeterWidget(this);
    m_meterWidget = meterStrip;
    root->addWidget(meterStrip);

    // --- Group 1: Tone & Dynamics (6 knobs) ---
    auto* toneBox = new QGroupBox("TONE & DYNAMICS");
    auto* toneGrid = new QGridLayout(toneBox);
    toneGrid->setHorizontalSpacing(bbui::gapM());
    toneGrid->setVerticalSpacing(bbui::gapS());
    m_trim = addKnob(toneGrid, 0, 0, "TRIM", -180, 180, 0,
                     "Input gain before the gate and compressors (-18 to +18 dB; preserved across preset changes).",
                     true, " dB", 0.1, 1);
    m_gate = addKnob(toneGrid, 0, 1, "GATE", 0, 100, 25,
                     "Front-end downward expander / noise gate (0% = off, higher = tighter silence suppression).");
    m_warmth = addKnob(toneGrid, 0, 2, "WARMTH", 0, 100, 45,
                       "Rich low-mid chest body + warm tube saturation.");
    m_clarity = addKnob(toneGrid, 0, 3, "CLARITY", 0, 100, 55,
                        "Vocal presence and airy top-end brightness.");
    m_comp = addKnob(toneGrid, 0, 4, "COMP", 0, 100, 55,
                     "Smooths loud and quiet singing so your voice stays upfront.");
    m_deess = addKnob(toneGrid, 0, 5, "DE-ESS", 0, 100, 50,
                      "Tames sharp 's' and 'sh' sibilance (5.5-10 kHz band-pass).");
    root->addWidget(toneBox);

    // --- Group 2: Space & Depth + Group 3: Pitch Correction ---
    auto* midRow = new QHBoxLayout;
    midRow->setSpacing(bbui::gapM());

    auto* spaceBox = new QGroupBox("SPACE & DEPTH");
    auto* spaceGrid = new QGridLayout(spaceBox);
    spaceGrid->setHorizontalSpacing(bbui::gapM());
    spaceGrid->setVerticalSpacing(bbui::gapS());
    m_reverb = addKnob(spaceGrid, 0, 0, "REVERB", 0, 100, 38,
                       "Studio plate reverb amount (0% = completely dry).");
    m_room = addKnob(spaceGrid, 0, 1, "ROOM", 0, 100, 45,
                     "Tight cozy booth (low) to big spacious hall (high).");
    m_slap = addKnob(spaceGrid, 0, 2, "SLAPBACK", 0, 100, 35,
                     "Wide stereo Haas slapback echo for thickness.");
    midRow->addWidget(spaceBox, 3);

    auto* tuneBox = new QGroupBox("PITCH CORRECTION");
    auto* tuneGrid = new QGridLayout(tuneBox);
    tuneGrid->setHorizontalSpacing(bbui::gapM());
    tuneGrid->setVerticalSpacing(bbui::gapS());
    m_tune = addKnob(tuneGrid, 0, 0, "TUNE", 0, 100, 0,
                     "Auto-Tune correction strength (0% = bypassed for zero latency, 75-95% = locked vocals).");
    m_speed = addKnob(tuneGrid, 0, 1, "SPEED", 0, 100, 25,
                      "0% = instant pop pitch-lock, 30-50% = natural smooth vibrato.");
    connect(m_tune, &Knob::valueChanged, this, [this](int v) {
        if (v > 0) m_lastTune = v;
        updateTuneUi();
    });

    auto* scaleCol = new QVBoxLayout;
    scaleCol->setSpacing(bbui::gapXS());
    m_tuneToggleBtn = new QPushButton("Auto-Tune: OFF");
    m_tuneToggleBtn->setCheckable(true);
    m_tuneToggleBtn->setProperty("role", "eq");
    m_tuneToggleBtn->setFixedHeight(bbui::rowH());
    m_tuneToggleBtn->setToolTip("1-click Auto-Tune power toggle (0% bypasses patchbay for zero latency)");
    connect(m_tuneToggleBtn, &QPushButton::toggled, this, [this](bool on) {
        if (m_updating) return;
        if (on) {
            m_tune->setValue(m_lastTune > 0 ? m_lastTune : 80);
        } else {
            if (m_tune->value() > 0) m_lastTune = m_tune->value();
            m_tune->setValue(0);
        }
        updateTuneUi();
    });
    scaleCol->addWidget(m_tuneToggleBtn);

    scaleCol->addWidget(makeCap("KEY / SCALE"));
    m_scale = new QComboBox;
    for (int i = 0; i < (int)(sizeof(kScales) / sizeof(kScales[0])); ++i)
        m_scale->addItem(QString::fromUtf8(kScales[i]), i);
    m_scale->setToolTip("Pick the song key for cleaner pitch correction (or Chromatic for any note).");
    connect(m_scale, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating) return;
        updateTuneUi();
        pushValues();
    });
    scaleCol->addWidget(m_scale);

    m_scaleHint = new QLabel("Pick song key for locked singing");
    m_scaleHint->setProperty("role", "caption");
    m_scaleHint->setWordWrap(true);
    scaleCol->addWidget(m_scaleHint);
    scaleCol->addStretch(1);
    tuneGrid->addLayout(scaleCol, 0, 2, 2, 1, Qt::AlignVCenter);
    midRow->addWidget(tuneBox, 3);

    root->addLayout(midRow);

    // --- Footer ---
    auto* foot = new QHBoxLayout;
    foot->setSpacing(bbui::gapS());
    foot->addWidget(m_status.widget(), 1);

    auto* resetBtn = new QPushButton("Reset to Preset");
    connect(resetBtn, &QPushButton::clicked, this, [this] {
        const QString cur = m_preset->currentData().toString();
        applyPreset(findPreset(m_presets, cur) ? cur : m_presets.first().name);
    });
    foot->addWidget(resetBtn);

    auto* advBtn = new QPushButton("Advanced: Carla Rack...");
    advBtn->setToolTip("Open full Carla Patchbay with raw LV2 plugin windows");
    connect(advBtn, &QPushButton::clicked, this, [this] {
        emit openAdvancedRackRequested();
        accept();
    });
    foot->addWidget(advBtn);

    auto* closeBtn = new QPushButton("Close");
    closeBtn->setProperty("cta", "primary");
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    foot->addWidget(closeBtn);
    root->addLayout(foot);

    rebuildPresetCombo(QString::fromUtf8(kBuiltinPresets[0].name));

    m_pushTimer = new QTimer(this);
    m_pushTimer->setSingleShot(true);
    connect(m_pushTimer, &QTimer::timeout, this, &VocalDialog::pushValues);

    m_meterTimer = new QTimer(this);
    m_meterTimer->setInterval(66);
    connect(m_meterTimer, &QTimer::timeout, this, &VocalDialog::pollMeters);
    m_meterTimer->start();

    loadCurrentState();
    bbdlg::tameDefaults(this, closeBtn);
    bbdlg::rememberGeometry(this, "vocalDialog");
}

void VocalDialog::rebuildPresetCombo(const QString& selectName)
{
    QSignalBlocker b(m_preset);
    m_preset->clear();
    bool insertedCustomSep = false;
    for (const auto& p : m_presets) {
        if (!p.builtin && !insertedCustomSep) {
            m_preset->insertSeparator(m_preset->count());
            insertedCustomSep = true;
        }
        m_preset->addItem(p.name, p.name);
    }
    m_preset->insertSeparator(m_preset->count());
    m_preset->addItem("(Custom)", QStringLiteral("Custom"));
    int idx = m_preset->findData(selectName);
    if (idx < 0) idx = m_preset->findData(QStringLiteral("Custom"));
    m_preset->setCurrentIndex(idx >= 0 ? idx : 0);
    updatePresetButtons();
}

void VocalDialog::refreshPresetsFromArray(const QJsonArray& arr, const QString& selectName)
{
    if (!arr.isEmpty()) {
        m_presets = parsePresetsArray(arr);
        rebuildPresetCombo(selectName);
    }
}

void VocalDialog::updatePresetButtons()
{
    if (!m_delPresetBtn || !m_preset) return;
    const QString cur = m_preset->currentData().toString();
    const VocalPresetEntry* p = findPreset(m_presets, cur);
    m_delPresetBtn->setEnabled(p != nullptr && !p->builtin);
}

void VocalDialog::updateDesc(const QString& preset)
{
    if (const VocalPresetEntry* p = findPreset(m_presets, preset)) {
        m_desc->setText(p->desc);
    } else {
        m_desc->setText("Custom tweaks \u2014 live on Cable 2.");
    }
}

void VocalDialog::updateTuneUi()
{
    const bool active = m_tune && m_tune->value() > 0;
    if (m_tuneToggleBtn) {
        QSignalBlocker b(m_tuneToggleBtn);
        m_tuneToggleBtn->setChecked(active);
        m_tuneToggleBtn->setText(active ? QStringLiteral("Auto-Tune: ON")
                                        : QStringLiteral("Auto-Tune: OFF"));
    }
    if (m_scaleHint && m_scale) {
        const bool showHint = active && m_scale->currentData().toInt() == 0;
        m_scaleHint->setVisible(showHint);
    }
}

void VocalDialog::applyStateToUi(const QString& preset, const QJsonObject& vals,
                                 const QString& channel, bool bypass)
{
    m_updating = true;
    auto setK = [](Knob* k, double v) {
        if (k && !k->isDragging()) k->setValue(int(std::lround(v)));
    };
    if (m_trim && !m_trim->isDragging())
        m_trim->setValue(int(std::lround(vals.value("input_trim").toDouble(0.0) * 10.0)));
    setK(m_gate, vals.value("gate").toDouble(25));
    setK(m_warmth, vals.value("warmth").toDouble(45));
    setK(m_clarity, vals.value("clarity").toDouble(55));
    setK(m_comp, vals.value("compression").toDouble(55));
    setK(m_deess, vals.value("deesser").toDouble(50));
    setK(m_reverb, vals.value("reverb").toDouble(38));
    setK(m_room, vals.value("room_size").toDouble(45));
    setK(m_slap, vals.value("slapback").toDouble(35));
    setK(m_tune, vals.value("autotune").toDouble(0));
    setK(m_speed, vals.value("tune_speed").toDouble(45));
    {
        QSignalBlocker b(m_scale);
        const int idx = m_scale->findData(vals.value("scale").toInt(0));
        m_scale->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (!channel.isEmpty() && m_channel) {
        QSignalBlocker b(m_channel);
        const int cidx = m_channel->findData(channel);
        if (cidx >= 0) m_channel->setCurrentIndex(cidx);
    }
    if (m_bypassBtn) {
        QSignalBlocker b(m_bypassBtn);
        m_bypass = bypass;
        m_bypassBtn->setChecked(bypass);
        m_bypassBtn->setText(bypass ? QStringLiteral("Bypass: DRY") : QStringLiteral("Bypass"));
    }
    {
        QSignalBlocker b(m_preset);
        int idx = m_preset->findData(preset);
        if (idx < 0) idx = m_preset->findData(QStringLiteral("Custom"));
        m_preset->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    updatePresetButtons();
    updateDesc(preset);
    if (m_tune && m_tune->value() > 0) m_lastTune = m_tune->value();
    updateTuneUi();
    m_updating = false;
}

QJsonObject VocalDialog::collectValues() const
{
    QJsonObject vals;
    vals["input_trim"] = m_trim->value() * 0.1;
    vals["gate"] = m_gate->value();
    vals["warmth"] = m_warmth->value();
    vals["clarity"] = m_clarity->value();
    vals["compression"] = m_comp->value();
    vals["deesser"] = m_deess->value();
    vals["reverb"] = m_reverb->value();
    vals["room_size"] = m_room->value();
    vals["slapback"] = m_slap->value();
    vals["autotune"] = m_tune->value();
    vals["tune_speed"] = m_speed->value();
    vals["scale"] = m_scale->currentData().toInt();
    return vals;
}

void VocalDialog::loadCurrentState()
{
    const QJsonObject offline = readOfflineState();
    applyStateToUi(offline.value("preset").toString("Studio Lead"),
                   offline.value("values").toObject(),
                   offline.value("input_channel").toString("mix"),
                   false);

    sendSocketRequestAsync(QJsonObject{{"cmd", "get"}}, this,
                           [this](bool ok, const QJsonObject& resp, const QString&) {
        m_daemonOnline = ok;
        m_bypassBtn->setEnabled(ok);
        if (!ok) m_bypassBtn->setToolTip("Start Vocal Chain to use live dry A/B bypass");
        else     m_bypassBtn->setToolTip("Instant dry A/B compare bypass");

        if (ok) {
            const QJsonObject st = resp.value("state").toObject();
            const QString pname = st.value("preset").toString("Studio Lead");
            refreshPresetsFromArray(resp.value("presets").toArray(), pname);
            applyStateToUi(pname,
                           st.value("values").toObject(),
                           st.value("input_channel").toString("mix"),
                           resp.value("bypass").toBool(false));
            if (auto* mw = static_cast<VocalMeterWidget*>(m_meterWidget)) {
                mw->setOnline(true,
                              resp.value("linked").toBool(false),
                              resp.value("bypass").toBool(false),
                              resp.value("autotune_inline").toBool(false),
                              m_channel->currentText());
            }
            m_status.say("Connected live to vocal daemon", 2500);
        } else {
            if (auto* mw = static_cast<VocalMeterWidget*>(m_meterWidget)) {
                mw->setOnline(false, false, false, false, m_channel->currentText());
            }
            m_status.say("Vocal Chain is off \u2014 changes saved for next start", 3500);
        }
    });
}

void VocalDialog::pollMeters()
{
    if (!isVisible() || m_meterInFlight) return;
    m_meterInFlight = true;
    sendSocketRequestAsync(QJsonObject{{"cmd", "meters"}}, this,
                           [this](bool ok, const QJsonObject& resp, const QString&) {
        m_meterInFlight = false;
        const bool wasOnline = m_daemonOnline;
        m_daemonOnline = ok;
        if (m_bypassBtn && ok != wasOnline) {
            m_bypassBtn->setEnabled(ok);
            m_bypassBtn->setToolTip(ok ? "Instant dry A/B compare bypass"
                                       : "Start Vocal Chain to use live dry A/B bypass");
        }
        auto* mw = static_cast<VocalMeterWidget*>(m_meterWidget);
        if (!mw) return;
        if (!ok) {
            mw->setOnline(false, false, false, false, m_channel->currentText());
            return;
        }
        const bool byp = resp.value("bypass").toBool(false);
        mw->setOnline(true,
                      resp.value("linked").toBool(false),
                      byp,
                      resp.value("autotune_inline").toBool(false),
                      m_channel->currentText());
        mw->setMeters(resp.value("meters").toObject());
    }, 220);
}

void VocalDialog::dispatchNextRequest()
{
    if (m_reqInFlight) return;
    if (!m_pendingPreset.isEmpty()) {
        const QString name = m_pendingPreset;
        m_pendingPreset.clear();
        m_hasPendingPush = false;
        startPresetRequest(name);
        return;
    }
    if (m_hasPendingPush) {
        m_hasPendingPush = false;
        startPushRequest();
    }
}

void VocalDialog::applyPreset(const QString& name)
{
    const VocalPresetEntry* p = findPreset(m_presets, name);
    if (!p) return;
    const QString pName = p->name;
    QJsonObject mergedVals = p->values;
    mergedVals["input_trim"] = m_trim ? (m_trim->value() * 0.1) : 0.0;
    mergedVals["scale"] = m_scale ? m_scale->currentData().toInt() : 0;
    applyStateToUi(pName, mergedVals, m_channel->currentData().toString(), m_bypass);
    emit presetChanged(pName);

    if (m_reqInFlight) {
        m_pendingPreset = pName;
        m_hasPendingPush = false;
        return;
    }
    startPresetRequest(pName);
}

void VocalDialog::startPresetRequest(const QString& name)
{
    const VocalPresetEntry* p = findPreset(m_presets, name);
    if (!p) return;
    const VocalPresetEntry def = *p;
    m_reqInFlight = true;
    sendSocketRequestAsync(QJsonObject{{"cmd", "preset"}, {"name", def.name}},
                           this,
                           [this, def](bool ok, const QJsonObject& resp, const QString&) {
        m_reqInFlight = false;
        if (ok) {
            if (!m_hasPendingPush && m_pendingPreset.isEmpty()) {
                const QJsonObject st = resp.value("state").toObject();
                const QString active = st.value("preset").toString(def.name);
                refreshPresetsFromArray(resp.value("presets").toArray(), active);
                applyStateToUi(active,
                               st.value("values").toObject(),
                               st.value("input_channel").toString(),
                               resp.value("bypass").toBool(m_bypass));
                m_status.say(QString("Applied \"%1\" live").arg(active));
                emit presetChanged(active);
            }
        } else {
            QJsonObject st = readOfflineState();
            const double trim = m_trim ? (m_trim->value() * 0.1) : 0.0;
            const int scale = m_scale ? m_scale->currentData().toInt() : 0;
            QJsonObject vals = def.values;
            vals["input_trim"] = trim;
            vals["scale"] = scale;
            st["preset"] = def.name;
            st["values"] = vals;
            st["input_channel"] = m_channel->currentData().toString();
            writeOfflineState(st);
            if (!m_hasPendingPush && m_pendingPreset.isEmpty()) {
                m_status.say(QString("Saved \"%1\" (will apply on Start)").arg(def.name));
                emit presetChanged(def.name);
            }
        }
        dispatchNextRequest();
    });
}

void VocalDialog::pushValues()
{
    if (m_reqInFlight) {
        m_hasPendingPush = true;
        m_pendingPreset.clear();
        return;
    }
    startPushRequest();
}

void VocalDialog::startPushRequest()
{
    const QJsonObject vals = collectValues();
    m_reqInFlight = true;
    sendSocketRequestAsync(QJsonObject{{"cmd", "set"}, {"values", vals}}, this,
                           [this, vals](bool ok, const QJsonObject& resp, const QString&) {
        m_reqInFlight = false;
        QString pname;
        if (ok) {
            pname = resp.value("state").toObject().value("preset").toString("Custom");
        } else {
            pname = matchPresetName(m_presets, vals);
            QJsonObject st = readOfflineState();
            st["preset"] = pname;
            st["values"] = vals;
            st["input_channel"] = m_channel->currentData().toString();
            writeOfflineState(st);
        }
        if (!m_hasPendingPush && m_pendingPreset.isEmpty()) {
            QSignalBlocker b(m_preset);
            int idx = m_preset->findData(pname);
            if (idx < 0) idx = m_preset->findData(QStringLiteral("Custom"));
            m_preset->setCurrentIndex(idx >= 0 ? idx : 0);
            updatePresetButtons();
            updateDesc(pname);
            emit presetChanged(pname);
        }
        dispatchNextRequest();
    });
}

void VocalDialog::saveCustomPreset()
{
    bool okInput = false;
    QString suggested = m_preset->currentData().toString();
    if (suggested == QLatin1String("Custom") || isBuiltinName(suggested)) suggested.clear();
    const QString name = QInputDialog::getText(
        this, "Save Custom Preset", "Preset name:", QLineEdit::Normal, suggested, &okInput).trimmed();
    if (!okInput || name.isEmpty()) return;
    if (name.compare("Custom", Qt::CaseInsensitive) == 0 || isBuiltinName(name)) {
        QMessageBox::warning(this, "Save Preset",
            QString("Cannot overwrite built-in preset \"%1\". Choose another name.").arg(name));
        return;
    }

    const QJsonObject curVals = collectValues();
    sendSocketRequestAsync(
        QJsonObject{{"cmd", "save_preset"}, {"name", name}, {"description", "Custom user vocal preset."}},
        this,
        [this, name, curVals](bool ok, const QJsonObject& resp, const QString& err) {
            if (ok) {
                const QJsonObject st = resp.value("state").toObject();
                const QString active = st.value("preset").toString(name);
                refreshPresetsFromArray(resp.value("presets").toArray(), active);
                updatePresetButtons();
                updateDesc(active);
                emit presetsUpdated();
                emit presetChanged(active);
                m_status.say(QString("Saved custom preset \"%1\"").arg(active), 3000);
                return;
            }
            if (!err.isEmpty() && !err.contains("timed out", Qt::CaseInsensitive)
                && !err.contains("Connection", Qt::CaseInsensitive)
                && !err.contains("not found", Qt::CaseInsensitive)
                && !err.contains("Socket", Qt::CaseInsensitive)) {
                // Offline fallback only on daemon-not-running errors; report server validation errors.
                if (m_daemonOnline) {
                    QMessageBox::warning(this, "Save Preset", err);
                    return;
                }
            }
            // Offline save
            QJsonObject storedVals = curVals;
            storedVals["input_trim"] = 0.0;
            bool replaced = false;
            for (auto& p : m_presets) {
                if (!p.builtin && p.name.compare(name, Qt::CaseInsensitive) == 0) {
                    p.name = name;
                    p.values = storedVals;
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                m_presets.push_back({ name, QStringLiteral("Custom user vocal preset."), storedVals, false });
            }
            saveUserPresetsOffline(m_presets);
            QJsonObject st = readOfflineState();
            st["preset"] = name;
            st["values"] = curVals;
            st["input_channel"] = m_channel->currentData().toString();
            writeOfflineState(st);
            rebuildPresetCombo(name);
            updateDesc(name);
            emit presetsUpdated();
            emit presetChanged(name);
            m_status.say(QString("Saved custom preset \"%1\" offline").arg(name), 3000);
        });
}

void VocalDialog::deleteCustomPreset()
{
    const QString name = m_preset->currentData().toString();
    const VocalPresetEntry* p = findPreset(m_presets, name);
    if (!p || p->builtin) return;

    if (QMessageBox::question(this, "Delete Preset",
            QString("Delete custom vocal preset \"%1\"?").arg(p->name)) != QMessageBox::Yes) {
        return;
    }

    const QString target = p->name;
    sendSocketRequestAsync(
        QJsonObject{{"cmd", "delete_preset"}, {"name", target}},
        this,
        [this, target](bool ok, const QJsonObject& resp, const QString& err) {
            if (ok) {
                const QJsonObject st = resp.value("state").toObject();
                const QString active = st.value("preset").toString("Custom");
                refreshPresetsFromArray(resp.value("presets").toArray(), active);
                updatePresetButtons();
                updateDesc(active);
                emit presetsUpdated();
                emit presetChanged(active);
                m_status.say(QString("Deleted preset \"%1\"").arg(target), 3000);
                return;
            }
            if (m_daemonOnline) {
                QMessageBox::warning(this, "Delete Preset", err);
                return;
            }
            m_presets.erase(
                std::remove_if(m_presets.begin(), m_presets.end(), [&](const VocalPresetEntry& e) {
                    return !e.builtin && e.name.compare(target, Qt::CaseInsensitive) == 0;
                }),
                m_presets.end());
            saveUserPresetsOffline(m_presets);
            QJsonObject st = readOfflineState();
            st["preset"] = matchPresetName(m_presets, st.value("values").toObject());
            writeOfflineState(st);
            const QString active = st.value("preset").toString("Custom");
            rebuildPresetCombo(active);
            updateDesc(active);
            emit presetsUpdated();
            emit presetChanged(active);
            m_status.say(QString("Deleted preset \"%1\" offline").arg(target), 3000);
        });
}
