// betterbanana GUI - Living Flow Stage implementation (translucent liquid glass + bezier ribbons).
#include "flowstage.h"
#include "color.h"
#include "theme.h"
#include "uihelpers.h"

#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QLocalSocket>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPushButton>
#include <QRadialGradient>
#include <QSaveFile>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>

using namespace bb;

namespace {

struct FlowPalette {
    QColor core;
    QColor glow;
    QColor light;
    QColor deep;
    const char* defaultTitle;
    const char* defaultSub;
};

struct FlowStripMeta {
    const char* defaultTitle;
    const char* defaultSub;
};

const FlowStripMeta kFlowStripMeta[kStrips] = {
    { "My Mic",         "Hardware In 1" },
    { "Spotify / Music","Hardware In 2" },
    { "Vocal Chain",    "Cable 2 \u00B7 LV2" },
    { "System & Games", "Main VAIO" },
    { "Discord Voice",  "Voice Calls \u00B7 AUX" },
    { "Media Player",   "VAIO3" },
};

inline QColor withAlpha(QColor c, int a) { c.setAlpha(a); return c; }

inline FlowPalette flowStripPalette(int idx)
{
    idx = std::clamp(idx, 0, kStrips - 1);
    const Theme& t = theme();
    const QColor cores[kStrips] = {
        t.meterHigh, // 0: Mic - Coral / Peach
        t.busA,      // 1: Music - Primary Bus A Accent
        t.eqOn,      // 2: Vocal Chain - Violet / Accent
        t.busB,      // 3: System - Bus B Cyan / Blue
        t.mono,      // 4: Discord - Indigo / Teal
        t.solo,      // 5: Media - Warm Amber / Apricot
    };
    const QColor c = cores[idx];
    return {
        c,
        withAlpha(c, 175),
        c.lighter(t.dark ? 124 : 112),
        c.darker(t.dark ? 128 : 118),
        kFlowStripMeta[idx].defaultTitle,
        kFlowStripMeta[idx].defaultSub,
    };
}

inline QColor flowBusAccent(int bus)
{
    bus = std::clamp(bus, 0, kBuses - 1);
    const Theme& t = theme();
    const QColor accs[kBuses] = {
        t.busA,      // A1 Headphones
        t.busB,      // A2 Speakers
        t.eqOn,      // A3 Stream
        t.solo,      // B1 Virtual Out
        t.meterHigh, // B2 Virtual Mic Bus
    };
    return accs[bus];
}

const char* const kFlowBusNames[kBuses] = {
    "Headphones \u00B7 A1", "Speakers \u00B7 A2", "Discord Stream \u00B7 A3",
    "Main Out \u00B7 B1", "Mic Bus \u00B7 B2"
};

const char* const kFlowScales[] = {
    "Chromatic",
    "C Major",  "Db Major", "D Major",  "Eb Major", "E Major",  "F Major",
    "F# Major", "G Major",  "Ab Major", "A Major",  "Bb Major", "B Major",
    "C Minor",  "Db Minor", "D Minor",  "Eb Minor", "E Minor",  "F Minor",
    "F# Minor", "G Minor",  "Ab Minor", "A Minor",  "Bb Minor", "B Minor",
};

const char* const kShortScale[] = {
    "Chrom",
    "C Maj", "Db Maj", "D Maj", "Eb Maj", "E Maj", "F Maj",
    "F# Maj", "G Maj", "Ab Maj", "A Maj", "Bb Maj", "B Maj",
    "C Min", "Db Min", "D Min", "Eb Min", "E Min", "F Min",
    "F# Min", "G Min", "Ab Min", "A Min", "Bb Min", "B Min",
};

// Note names for 5-line pitch grid per scale mode (major vs minor intervals in semitones)
const char* const kRootNames[12] = {
    "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"
};

constexpr double kMinDb = -60.0;
constexpr double kMaxDb = 12.0;

inline double dbToFrac(double db)
{
    return std::clamp((db - kMinDb) / (kMaxDb - kMinDb), 0.0, 1.0);
}

inline double fracToDb(double f)
{
    return std::clamp(kMinDb + std::clamp(f, 0.0, 1.0) * (kMaxDb - kMinDb), kMinDb, kMaxDb);
}

inline double linToDb(float lin)
{
    if (lin <= 1e-5f) return -60.0;
    return std::clamp(20.0 * std::log10(double(lin)), -60.0, 6.0);
}

inline float linToPerceptual(float lin)
{
    const double db = linToDb(lin);
    if (db <= -57.5) return 0.0f;
    return std::clamp(float((db + 58.0) / 58.0), 0.0f, 1.0f);
}

// ---------------------------------------------------------------------------
// Vocal Daemon IPC helpers (shared paths & async socket protocol)
// ---------------------------------------------------------------------------
QString flowCfgDir()
{
    QString cfg = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (cfg.isEmpty()) cfg = QDir::homePath() + "/.config";
    return cfg + "/betterbanana";
}

QString flowStatePath()   { return flowCfgDir() + "/vocal-state.json"; }
QString flowPresetsPath() { return flowCfgDir() + "/vocal-presets.json"; }

QString flowSocketPath()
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

QJsonObject defaultFlowVocalState()
{
    QJsonObject v;
    v["input_trim"] = 0.0;
    v["gate"] = 25.0;
    v["warmth"] = 48.0;
    v["clarity"] = 68.0;
    v["compression"] = 62.0;
    v["deesser"] = 55.0;
    v["reverb"] = 42.0;
    v["room_size"] = 52.0;
    v["slapback"] = 36.0;
    v["autotune"] = 78.0;
    v["scale"] = 13; // C Minor
    v["tune_speed"] = 22.0;

    QJsonObject st;
    st["preset"] = QStringLiteral("Studio Singing");
    st["input_channel"] = QStringLiteral("mix");
    st["values"] = v;
    return st;
}

QJsonObject readOfflineVocal()
{
    QFile f(flowStatePath());
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject() && doc.object().value("values").isObject())
            return doc.object();
    }
    return defaultFlowVocalState();
}

void writeOfflineVocal(const QJsonObject& st)
{
    QDir().mkpath(QFileInfo(flowStatePath()).absolutePath());
    QSaveFile f(flowStatePath());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(st).toJson(QJsonDocument::Indented));
        f.commit();
    }
}

QStringList allVocalPresetNamesOffline()
{
    QStringList list = {
        "Studio Singing", "Tuned Pop", "Lush Ballad", "Broadcast / Talk",
        "Studio Lead", "Close & Warm", "Crisp Pop", "Clean Dry"
    };
    QFile f(flowPresetsPath());
    if (!f.open(QIODevice::ReadOnly)) return list;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isArray()) return list;
    for (const QJsonValue& val : doc.array()) {
        if (!val.isObject()) continue;
        const QString n = val.toObject().value("name").toString().trimmed();
        if (!n.isEmpty() && !list.contains(n, Qt::CaseInsensitive)) list << n;
    }
    return list;
}

void sendFlowVocalAsync(
    const QJsonObject& req, QObject* ctx,
    std::function<void(bool ok, const QJsonObject& resp, const QString& err)> done,
    int timeoutMs = 400)
{
    using Fn = std::function<void(bool, const QJsonObject&, const QString&)>;
    auto cb = std::make_shared<Fn>(std::move(done));
    auto* sock = new QLocalSocket(ctx);
    auto buf = std::make_shared<QByteArray>();
    auto* timer = new QTimer(sock);
    timer->setSingleShot(true);

    auto finish = [sock, timer, cb](bool ok, const QJsonObject& obj, const QString& err) {
        if (!*cb) return;
        Fn call = std::move(*cb);
        *cb = nullptr;
        timer->stop();
        sock->abort();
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
            finish(false, {}, QStringLiteral("Invalid reply"));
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
        finish(false, {}, QStringLiteral("Closed"));
    });
    QObject::connect(timer, &QTimer::timeout, ctx, [finish]() {
        finish(false, {}, QStringLiteral("Timeout"));
    });

    timer->start(timeoutMs);
    sock->connectToServer(flowSocketPath());
}

// ---------------------------------------------------------------------------
// Translucent Liquid-Glass Primitives & Liquid Wave Fader Bar
// ---------------------------------------------------------------------------
void drawTranslucentGlassCard(QPainter& p, const QRectF& rect, double radius,
                              const QColor& tint, bool highlighted, bool selected)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    const Theme& t = theme();
    QPainterPath clip;
    clip.addRoundedRect(rect, radius, radius);
    p.setClipPath(clip);

    // Semi-translucent frosted glass derived from active Theme
    QLinearGradient base(rect.topLeft(), rect.bottomLeft());
    const QColor cTop = bbcolor::nudge(t.panelAlt, t.dark ? 4.0 : 3.5);
    const QColor cMid = t.panel;
    const QColor cBot = bbcolor::nudge(t.well, t.dark ? -2.0 : -1.5);
    const int a0 = t.dark ? (highlighted ? 196 : 172) : (highlighted ? 214 : 194);
    const int a1 = t.dark ? (highlighted ? 206 : 186) : (highlighted ? 222 : 204);
    const int a2 = t.dark ? (highlighted ? 216 : 198) : (highlighted ? 232 : 214);
    base.setColorAt(0.0,  withAlpha(cTop, a0));
    base.setColorAt(0.55, withAlpha(cMid, a1));
    base.setColorAt(1.0,  withAlpha(cBot, a2));
    p.fillRect(rect, base);

    // Subtle colored corner ambient refraction matching channel hue
    QRadialGradient tintGlow(QPointF(rect.left() + rect.width() * 0.18, rect.top() + 18),
                             rect.width() * 0.85);
    QColor g0 = tint;
    g0.setAlpha(selected ? (t.dark ? 46 : 36) : (highlighted ? 30 : 18));
    tintGlow.setColorAt(0.0, g0);
    tintGlow.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(rect, tintGlow);

    // Crisp top-edge frosted specular sheen
    QLinearGradient sheen(rect.topLeft(), QPointF(rect.left(), rect.top() + rect.height() * 0.28));
    sheen.setColorAt(0.0, QColor(255, 255, 255, t.dark ? (selected ? 26 : 16) : (selected ? 110 : 75)));
    sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
    p.fillRect(rect, sheen);

    p.restore();

    // Outer specular glass rim
    QColor rim;
    if (selected) {
        rim = withAlpha(tint, 200);
    } else {
        rim = bbcolor::mix(tint, t.border, 0.58);
        rim.setAlpha(highlighted ? (t.dark ? 120 : 185) : (t.dark ? 78 : 135));
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(rim, selected ? 1.35 : 1.0));
    p.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

void drawHorizontalLiquidBar(QPainter& p, const QRectF& barRect, double gainFrac,
                             float meterLevel, float peakHold, double phase,
                             const QColor& colLight, const QColor& colCore,
                             const QColor& colDeep, bool muted, bool activeRoute)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    const Theme& t = theme();
    const qreal rad = barRect.height() * 0.5;
    QPainterPath troughClip;
    troughClip.addRoundedRect(barRect, rad, rad);

    // Recessed glass trough
    p.setPen(QPen(withAlpha(t.border, t.dark ? 95 : 165), 1.0));
    p.setBrush(withAlpha(t.well, t.dark ? 210 : 230));
    p.drawRoundedRect(barRect, rad, rad);

    p.setClipPath(troughClip);

    // 1. Gain setpoint soft translucent glass fill (shows fader level even during silence)
    if (gainFrac > 0.01) {
        const qreal gainW = gainFrac * barRect.width();
        QLinearGradient sg(barRect.topLeft(), QPointF(barRect.left() + gainW, barRect.top()));
        const int setA = muted ? 34 : (activeRoute ? 68 : 42);
        sg.setColorAt(0.0, withAlpha(colDeep, setA));
        sg.setColorAt(1.0, withAlpha(colCore, setA));
        p.setPen(Qt::NoPen);
        p.setBrush(sg);
        p.drawRect(QRectF(barRect.left(), barRect.top(), gainW, barRect.height()));
    }

    // 2. Dancing live audio liquid wave meter (reacts vividly to incoming audio!)
    if (meterLevel > 0.015f) {
        const qreal fillX = barRect.left() + meterLevel * barRect.width();
        const double waveAmp = (meterLevel > 0.985f) ? 0.0 : (1.8 + std::min<double>(meterLevel * 7.5, 5.5));

        auto buildWaveCol = [&](double ph, double xShift, double ampScale) {
            QPainterPath wp;
            wp.moveTo(barRect.left() - 2, barRect.top() - 2);
            const int steps = 14;
            for (int i = 0; i <= steps; ++i) {
                const double tt = double(i) / steps;
                const double y = barRect.top() + tt * barRect.height();
                const double x = fillX + xShift +
                    std::sin(tt * 2.0 * M_PI * 0.9 + ph) * (waveAmp * ampScale);
                wp.lineTo(std::clamp(x, barRect.left(), barRect.right() + 4.0), y);
            }
            wp.lineTo(barRect.left() - 2, barRect.bottom() + 2);
            wp.closeSubpath();
            return wp;
        };

        const int liveA = muted ? 95 : (activeRoute ? 245 : 165);
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(colLight, muted ? 45 : 115));
        p.drawPath(buildWaveCol(phase * 1.45 + 1.6, 2.5, 0.9));

        QLinearGradient lg(barRect.topLeft(), QPointF(std::max(barRect.left() + 8.0, fillX), barRect.top()));
        lg.setColorAt(0.0, withAlpha(colDeep, liveA));
        lg.setColorAt(0.5, withAlpha(colCore, liveA));
        lg.setColorAt(1.0, withAlpha(colLight, liveA));
        p.setBrush(lg);
        p.drawPath(buildWaveCol(phase * 1.45, 0.0, 1.0));

        // Luminous fluid crest glow on top edge of wave
        QLinearGradient shine(barRect.topLeft(), QPointF(barRect.left(), barRect.center().y()));
        shine.setColorAt(0.0, QColor(255, 255, 255, muted ? 24 : (t.dark ? 78 : 115)));
        shine.setColorAt(1.0, QColor(255, 255, 255, 0));
        p.fillRect(QRectF(barRect.left(), barRect.top(), fillX - barRect.left(), barRect.height() * 0.55), shine);
    }

    // 3. Peak-hold pip
    if (peakHold > 0.03f) {
        const qreal px = std::clamp(barRect.left() + peakHold * barRect.width(),
                                    barRect.left() + 2.0, barRect.right() - 2.0);
        p.setPen(Qt::NoPen);
        p.setBrush(muted ? withAlpha(t.mute, 160)
                         : (t.dark ? QColor(255, 255, 255, 225) : withAlpha(t.text, 210)));
        p.drawRoundedRect(QRectF(px - 1.2, barRect.top() + 2.0, 2.4, barRect.height() - 4.0), 1.2, 1.2);
    }

    p.restore();

    // 4. Crisp fader setpoint thumb notch (unclipped, always indicates fader dB position)
    const qreal gx = std::clamp(barRect.left() + gainFrac * barRect.width(),
                                barRect.left() + 2.5, barRect.right() - 2.5);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(t.dark ? QColor(18, 22, 34, 175) : QColor(255, 255, 255, 210), 0.9));
    p.setBrush(muted ? withAlpha(dimOn(t, t.well), 210) : (t.dark ? QColor("#f5f8ff") : t.text));
    p.drawRoundedRect(QRectF(gx - 2.0, barRect.top() - 1.0, 4.0, barRect.height() + 2.0), 2.0, 2.0);
    p.restore();
}

void drawFlowIcon(QPainter& p, int idx, const QRectF& box, const QColor& col, bool isBus = false)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const qreal cx = box.center().x(), cy = box.center().y();
    const qreal s = std::min(box.width(), box.height()) * 0.42;
    QPen pen(col, 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

    if (!isBus) {
        switch (idx) {
        case 0: { // Mic
            p.setPen(pen);
            p.setBrush(QColor(col.red(), col.green(), col.blue(), 42));
            p.drawRoundedRect(QRectF(cx - s * 0.26, cy - s * 0.72, s * 0.52, s * 0.88), s * 0.26, s * 0.26);
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(cx - s * 0.5, cy - s * 0.4, s, s * 0.86), 195 * 16, 150 * 16);
            p.drawLine(QPointF(cx, cy + s * 0.46), QPointF(cx, cy + s * 0.74));
            break;
        }
        case 1: { // Music Note
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawEllipse(QRectF(cx - s * 0.58, cy + s * 0.2, s * 0.44, s * 0.34));
            p.drawEllipse(QRectF(cx + s * 0.14, cy + s * 0.08, s * 0.44, s * 0.34));
            p.setPen(pen);
            p.drawLine(QPointF(cx - s * 0.18, cy + s * 0.34), QPointF(cx - s * 0.18, cy - s * 0.58));
            p.drawLine(QPointF(cx + s * 0.54, cy + s * 0.22), QPointF(cx + s * 0.54, cy - s * 0.7));
            p.drawLine(QPointF(cx - s * 0.18, cy - s * 0.58), QPointF(cx + s * 0.54, cy - s * 0.7));
            break;
        }
        case 2: { // Vocal Waveform
            p.setPen(pen);
            QPainterPath w;
            w.moveTo(cx - s * 0.75, cy);
            w.lineTo(cx - s * 0.4, cy);
            w.lineTo(cx - s * 0.22, cy - s * 0.52);
            w.lineTo(cx + s * 0.04, cy + s * 0.58);
            w.lineTo(cx + s * 0.28, cy - s * 0.42);
            w.lineTo(cx + s * 0.46, cy);
            w.lineTo(cx + s * 0.75, cy);
            p.drawPath(w);
            break;
        }
        case 3: { // System Diamond / Wave
            p.setPen(pen);
            p.setBrush(QColor(col.red(), col.green(), col.blue(), 42));
            QPolygonF dia;
            dia << QPointF(cx, cy - s * 0.72) << QPointF(cx + s * 0.72, cy)
                << QPointF(cx, cy + s * 0.72) << QPointF(cx - s * 0.72, cy);
            p.drawPolygon(dia);
            break;
        }
        case 4: { // Discord Headset
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(cx - s * 0.64, cy - s * 0.64, s * 1.28, s * 1.2), 0, 180 * 16);
            p.setBrush(col);
            p.drawRoundedRect(QRectF(cx - s * 0.72, cy - s * 0.02, s * 0.26, s * 0.5), s * 0.1, s * 0.1);
            p.drawRoundedRect(QRectF(cx + s * 0.46, cy - s * 0.02, s * 0.26, s * 0.5), s * 0.1, s * 0.1);
            break;
        }
        default: { // Play triangle
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            QPainterPath t;
            t.moveTo(cx - s * 0.4, cy - s * 0.58);
            t.lineTo(cx + s * 0.58, cy);
            t.lineTo(cx - s * 0.4, cy + s * 0.58);
            t.closeSubpath();
            p.drawPath(t);
            break;
        }
        }
    } else {
        switch (idx) {
        case 0: { // Headphones
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(cx - s * 0.64, cy - s * 0.62, s * 1.28, s * 1.22), 0, 180 * 16);
            p.setBrush(col);
            p.drawRoundedRect(QRectF(cx - s * 0.74, cy - s * 0.02, s * 0.28, s * 0.52), s * 0.12, s * 0.12);
            p.drawRoundedRect(QRectF(cx + s * 0.46, cy - s * 0.02, s * 0.28, s * 0.52), s * 0.12, s * 0.12);
            break;
        }
        case 1: { // Speakers
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            QPolygonF spk;
            spk << QPointF(cx - s * 0.64, cy - s * 0.24) << QPointF(cx - s * 0.3, cy - s * 0.24)
                << QPointF(cx + s * 0.14, cy - s * 0.6) << QPointF(cx + s * 0.14, cy + s * 0.6)
                << QPointF(cx - s * 0.3, cy + s * 0.24) << QPointF(cx - s * 0.64, cy + s * 0.24);
            p.drawPolygon(spk);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(cx, cy - s * 0.34, s * 0.46, s * 0.68), -45 * 16, 90 * 16);
            p.drawArc(QRectF(cx + s * 0.06, cy - s * 0.54, s * 0.7, s * 1.08), -45 * 16, 90 * 16);
            break;
        }
        case 2: { // Broadcast Dish / Stream
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(cx - s * 0.7, cy - s * 0.7, s * 1.4, s * 1.4), 25 * 16, 130 * 16);
            p.drawArc(QRectF(cx - s * 0.44, cy - s * 0.44, s * 0.88, s * 0.88), 25 * 16, 130 * 16);
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawEllipse(QPointF(cx, cy + s * 0.2), s * 0.2, s * 0.2);
            p.drawLine(QPointF(cx, cy + s * 0.2), QPointF(cx, cy + s * 0.7));
            break;
        }
        default: { // Virtual Bus wave pill
            p.setPen(pen);
            p.drawRoundedRect(QRectF(cx - s * 0.65, cy - s * 0.42, s * 1.3, s * 0.84), s * 0.35, s * 0.35);
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawEllipse(QPointF(cx - s * 0.22, cy), s * 0.14, s * 0.14);
            p.drawEllipse(QPointF(cx + s * 0.22, cy), s * 0.14, s * 0.14);
            break;
        }
        }
    }
    p.restore();
}

void drawPortDot(QPainter& p, const QPointF& center, const QColor& col, bool lit, bool hovered, bool drawPlus = false)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const Theme& t = theme();
    if (lit || hovered) {
        QRadialGradient aura(center, hovered ? 12.5 : 9.5);
        QColor a0 = col; a0.setAlpha(hovered ? 170 : 120);
        aura.setColorAt(0.0, a0);
        aura.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(aura);
        p.drawEllipse(center, hovered ? 12.5 : 9.5, hovered ? 12.5 : 9.5);
    }
    const QColor rim = t.dark
        ? QColor(255, 255, 255, lit ? 225 : (hovered ? 175 : 70))
        : withAlpha(t.text, lit ? 190 : (hovered ? 165 : 75));
    p.setPen(QPen(rim, 1.4));
    p.setBrush(lit ? col : withAlpha(t.well, 235));
    const qreal r = hovered ? 5.8 : 4.8;
    p.drawEllipse(center, r, r);
    if (drawPlus && !lit && hovered) {
        p.setPen(QPen(withAlpha(t.text, 215), 1.3, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(center.x() - 2.3, center.y()), QPointF(center.x() + 2.3, center.y()));
        p.drawLine(QPointF(center.x(), center.y() - 2.3), QPointF(center.x(), center.y() + 2.3));
    }
    p.restore();
}

} // namespace

// ===========================================================================
// FlowSourceCard — left-column source card with liquid fader bar & port dot
// ===========================================================================
class FlowSourceCard : public QWidget {
public:
    FlowSourceCard(Shared* shm, int idx, QWidget* parent)
        : QWidget(parent), m_shm(shm), m_idx(idx)
    {
        setMouseTracking(true);
        setMinimumHeight(86);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setSelected(bool sel) { if (m_selected != sel) { m_selected = sel; update(); } }
    void setWavePhase(double ph) { m_phase = ph; }
    void setMeterLevel(float lv, float peak) { m_level = lv; m_peak = peak; }
    void setDeviceList(const QVector<QPair<QString, QString>>& sources, const QString& current)
    {
        m_sources = sources;
        m_currentDev = current;
        update();
    }

    QPoint portDotLocalPos() const { return QPoint(width() - 6, height() / 2); }
    int stripIndex() const { return m_idx; }

    std::function<void(int)>                 onSelect;
    std::function<void(int, bool)>           onHover;
    std::function<void()>                    onRouteChanged;
    std::function<void(int, const QPointF&)> onPortDragStart;
    std::function<void(const QPointF&)>      onPortDragMove;
    std::function<void(const QPointF&)>      onPortDragEnd;
    std::function<void(int)>                 onEq;
    std::function<void(int)>                 onFx;
    std::function<void(int, const QString&)> onDevice;
    std::function<void(int)>                 onAnalyze;
    std::function<void(int)>                 onMonitorSpec;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void enterEvent(QEnterEvent*) override { if (onHover) onHover(m_idx, true); }
    void leaveEvent(QEvent*) override {
        m_hoverMute = m_hoverBar = m_hoverPort = false;
        m_hoverBusDot = -1;
        if (onHover) onHover(m_idx, false);
        update();
    }

private:
    QRectF cardRect() const    { return QRectF(0.5, 0.5, width() - 9.0, height() - 1.0); }
    QRectF muteRect() const    { return QRectF(width() - 42.0, 11.0, 26.0, 22.0); }
    QRectF portHitRect() const { return QRectF(width() - 16.0, height() * 0.5 - 16.0, 16.0, 32.0); }
    QRectF busDotRect(int b) const {
        const qreal startX = width() - 48.0 - (kBuses * 9.0);
        return QRectF(startX + b * 9.0, 16.0, 8.0, 12.0);
    }
    int    hitBusDot(const QPointF& pos) const {
        for (int b = 0; b < kBuses; ++b)
            if (busDotRect(b).adjusted(-1, -3, 1, 3).contains(pos)) return b;
        return -1;
    }
    QRectF barRect() const  { return QRectF(12.0, height() - 27.0, width() - 92.0, 15.0); }

    QString cardTitle() const;
    QString cardSub() const;

    Shared* m_shm = nullptr;
    int     m_idx = 0;
    bool    m_selected = false;
    double  m_phase = 0.0;
    float   m_level = 0.0f;
    float   m_peak = 0.0f;
    bool    m_dragging = false;
    bool    m_draggingCable = false;
    bool    m_hoverMute = false;
    bool    m_hoverBar = false;
    bool    m_hoverPort = false;
    int     m_hoverBusDot = -1;
    QVector<QPair<QString, QString>> m_sources;
    QString m_currentDev;
};

QString FlowSourceCard::cardTitle() const
{
    return labelFor(m_shm, true, m_idx, QString::fromUtf8(kFlowStripMeta[m_idx].defaultTitle));
}

QString FlowSourceCard::cardSub() const
{
    if (m_idx < kHwStrips) {
        if (m_currentDev.isEmpty()) return QStringLiteral("No input device");
        for (const auto& s : m_sources)
            if (s.first == m_currentDev) return s.second;
        return m_currentDev;
    }
    return QString::fromUtf8(kFlowStripMeta[m_idx].defaultSub);
}

void FlowSourceCard::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const Theme& t = theme();
    const QColor dim = dimOn(t, t.panel);
    const FlowPalette pal = flowStripPalette(m_idx);
    const StripParams& sp = m_shm->strip[m_idx];
    const bool muted = sp.mute.load(std::memory_order_relaxed) != 0;
    const bool solo  = sp.solo.load(std::memory_order_relaxed) != 0;
    bool anyBus = false;
    for (int b = 0; b < kBuses && !anyBus; ++b)
        anyBus = sp.bus_on[b].load(std::memory_order_relaxed) != 0;

    const QRectF cr = cardRect();
    drawTranslucentGlassCard(p, cr, 16.0, pal.core, m_selected || anyBus, m_selected);

    // Icon badge (left top, subtle live-audio aura when signal present)
    const QRectF iconBox(12, 11, 28, 28);
    if (m_level > 0.03f && !muted) {
        QRadialGradient ig(iconBox.center(), 20.0);
        QColor g0 = pal.core;
        g0.setAlpha(int(std::min(155.0f, m_level * 165.0f)));
        ig.setColorAt(0.0, g0);
        ig.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(ig);
        p.drawEllipse(iconBox.center(), 20.0, 20.0);
    }
    p.setPen(QPen(withAlpha(pal.core, muted ? 60 : (80 + int(m_level * 120))), 1.0));
    p.setBrush(withAlpha(t.well, t.dark ? 195 : 220));
    p.drawRoundedRect(iconBox, 9, 9);
    drawFlowIcon(p, m_idx, iconBox.adjusted(3, 3, -3, -3), t.dark ? pal.light : pal.deep, false);

    // Title & device subtitle (clear of 5 mini bus-route dots + Mute button)
    QFont tf = font();
    tf.setPixelSize(12.5);
    tf.setWeight(QFont::DemiBold);
    p.setFont(tf);
    QFontMetrics fmT(tf);
    const int textW = std::max(40, int(cr.width() - 138));
    p.setPen(t.text);
    p.drawText(QRectF(47, 10, textW, 18), Qt::AlignVCenter | Qt::AlignLeft,
               fmT.elidedText(cardTitle(), Qt::ElideRight, textW));

    QFont sf = font();
    sf.setPixelSize(10.5);
    p.setFont(sf);
    QFontMetrics fmS(sf);
    p.setPen(dim);
    p.drawText(QRectF(47, 27, textW + 40, 14), Qt::AlignVCenter | Qt::AlignLeft,
               fmS.elidedText(cardSub(), Qt::ElideRight, textW + 40));

    // At-a-glance 5 mini bus route indicator dots (A1 A2 A3 B1 B2)
    for (int b = 0; b < kBuses; ++b) {
        const bool routed = sp.bus_on[b].load(std::memory_order_relaxed) != 0;
        const QPointF dc = busDotRect(b).center();
        const bool hdot = (m_hoverBusDot == b);
        if (routed) {
            const QColor c = flowBusAccent(b);
            p.setPen(QPen(withAlpha(t.text, hdot ? 220 : 80), 0.8));
            p.setBrush(c);
            p.drawEllipse(dc, hdot ? 3.2 : 2.6, hdot ? 3.2 : 2.6);
        } else {
            p.setPen(QPen(withAlpha(t.text, hdot ? 150 : 60), 0.9));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(dc, hdot ? 2.8 : 2.2, hdot ? 2.8 : 2.2);
        }
    }

    // Top-right Mute pill
    const QRectF mr = muteRect();
    p.setPen(QPen(muted ? withAlpha(t.mute, 195) : withAlpha(t.border, m_hoverMute ? 195 : 110), 1.0));
    p.setBrush(muted ? withAlpha(t.mute, 230) : withAlpha(t.panelAlt, 205));
    p.drawRoundedRect(mr, 8, 8);
    QFont mf = font();
    mf.setPixelSize(10.5);
    mf.setWeight(QFont::Bold);
    p.setFont(mf);
    p.setPen(muted ? onFill(t.mute) : (solo ? t.solo : dim));
    p.drawText(mr, Qt::AlignCenter, solo && !muted ? QStringLiteral("S") : QStringLiteral("M"));

    // Animated Horizontal Liquid Bar (gain setpoint + live audio wave meter + peak hold)
    const float db = sp.gain_db.load(std::memory_order_relaxed);
    const QRectF br = barRect();
    drawHorizontalLiquidBar(p, br, dbToFrac(db), m_level, m_peak, m_phase + m_idx * 1.1,
                            pal.light, pal.core, pal.deep, muted, anyBus);

    QFont dbf = font();
    dbf.setPixelSize(11);
    dbf.setWeight(QFont::DemiBold);
    p.setFont(dbf);
    p.setPen(t.text);
    p.drawText(QRectF(br.right() + 4, br.top() - 1, cr.right() - br.right() - 12, br.height() + 2),
               Qt::AlignVCenter | Qt::AlignRight, QString::asprintf("%+.1f dB", double(db)));

    // Right-edge glowing port dot
    drawPortDot(p, QPointF(portDotLocalPos()), pal.core, anyBus || m_selected, m_selected || m_hoverPort);
}

void FlowSourceCard::mousePressEvent(QMouseEvent* e)
{
    if (onSelect) onSelect(m_idx);
    if (e->button() != Qt::LeftButton) return;
    const QPointF pos = e->position();
    if (portHitRect().contains(pos)) {
        m_draggingCable = true;
        if (onPortDragStart) onPortDragStart(m_idx, e->globalPosition());
        return;
    }
    const int hb = hitBusDot(pos);
    if (hb >= 0) {
        const bool cur = m_shm->strip[m_idx].bus_on[hb].load(std::memory_order_relaxed) != 0;
        m_shm->strip[m_idx].bus_on[hb].store(cur ? 0 : 1, std::memory_order_relaxed);
        update();
        if (onRouteChanged) onRouteChanged();
        return;
    }
    if (muteRect().adjusted(-3, -3, 3, 3).contains(pos)) {
        const bool cur = m_shm->strip[m_idx].mute.load(std::memory_order_relaxed) != 0;
        m_shm->strip[m_idx].mute.store(cur ? 0 : 1, std::memory_order_relaxed);
        update();
        return;
    }
    if (barRect().adjusted(-4, -5, 4, 5).contains(pos)) {
        m_dragging = true;
        const double t = (pos.x() - barRect().left()) / std::max<double>(barRect().width(), 1.0);
        m_shm->strip[m_idx].gain_db.store(float(fracToDb(t)), std::memory_order_relaxed);
        update();
    }
}

void FlowSourceCard::mouseMoveEvent(QMouseEvent* e)
{
    if (m_draggingCable) {
        if (onPortDragMove) onPortDragMove(e->globalPosition());
        return;
    }
    const QPointF pos = e->position();
    const bool hm = muteRect().adjusted(-3, -3, 3, 3).contains(pos);
    const bool hb = barRect().adjusted(-4, -5, 4, 5).contains(pos);
    const bool hp = portHitRect().contains(pos);
    const int  hbd = hitBusDot(pos);
    if (hm != m_hoverMute || hb != m_hoverBar || hp != m_hoverPort || hbd != m_hoverBusDot) {
        m_hoverMute = hm;
        m_hoverBar = hb;
        m_hoverPort = hp;
        m_hoverBusDot = hbd;
        setCursor((hm || hp || hbd >= 0) ? Qt::PointingHandCursor
                                         : (hb ? Qt::SizeHorCursor : Qt::ArrowCursor));
        update();
    }
    if (m_dragging) {
        const double t = (pos.x() - barRect().left()) / std::max<double>(barRect().width(), 1.0);
        m_shm->strip[m_idx].gain_db.store(float(fracToDb(t)), std::memory_order_relaxed);
        update();
    }
}

void FlowSourceCard::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        if (m_draggingCable) {
            m_draggingCable = false;
            if (onPortDragEnd) onPortDragEnd(e->globalPosition());
        }
        m_dragging = false;
    }
}

void FlowSourceCard::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (barRect().adjusted(-4, -5, 4, 5).contains(e->position())) {
        m_shm->strip[m_idx].gain_db.store(0.0f, std::memory_order_relaxed);
        update();
        return;
    }
    if (e->position().y() < height() * 0.55) {
        bool ok = false;
        const QString v = QInputDialog::getText(this, "Rename Source", "Name:",
                                                QLineEdit::Normal, cardTitle(), &ok);
        if (ok) { setLabel(m_shm, true, m_idx, v.trimmed()); update(); }
    }
}

void FlowSourceCard::wheelEvent(QWheelEvent* e)
{
    if (barRect().adjusted(-8, -8, 40, 8).contains(e->position())) {
        const float cur = m_shm->strip[m_idx].gain_db.load(std::memory_order_relaxed);
        const float step = (e->modifiers() & Qt::ControlModifier) ? 0.5f : 1.5f;
        m_shm->strip[m_idx].gain_db.store(std::clamp(cur + (e->angleDelta().y() >= 0 ? step : -step),
                                                     float(kMinDb), float(kMaxDb)),
                                          std::memory_order_relaxed);
        update();
        e->accept();
    }
}

void FlowSourceCard::contextMenuEvent(QContextMenuEvent* e)
{
    if (onSelect) onSelect(m_idx);
    QMenu m(this);
    auto* rMenu = m.addMenu("Route to Destination");
    for (int b = 0; b < kBuses; ++b) {
        const bool on = m_shm->strip[m_idx].bus_on[b].load() != 0;
        const QString bn = labelFor(m_shm, false, b, QString::fromUtf8(kFlowBusNames[b]));
        QAction* a = rMenu->addAction(bn, [this, b, on] {
            m_shm->strip[m_idx].bus_on[b].store(on ? 0 : 1);
            update();
        });
        a->setCheckable(true);
        a->setChecked(on);
    }
    m.addSeparator();
    m.addAction("Show on Live Spectrum", [this] { if (onMonitorSpec) onMonitorSpec(m_idx); });
    m.addAction("Parametric EQ...", [this] { if (onEq) onEq(m_idx); });
    m.addAction("Voice Changer & FX...", [this] { if (onFx) onFx(m_idx); });
    if (m_idx < kHwStrips) {
        auto* dm = m.addMenu("Input Device");
        QAction* none = dm->addAction("(None)", [this] { if (onDevice) onDevice(m_idx, QString()); });
        none->setCheckable(true); none->setChecked(m_currentDev.isEmpty());
        dm->addSeparator();
        for (const auto& s : m_sources) {
            QAction* a = dm->addAction(s.second, [this, id = s.first] { if (onDevice) onDevice(m_idx, id); });
            a->setCheckable(true); a->setChecked(s.first == m_currentDev);
        }
        if (onAnalyze && !m_currentDev.isEmpty() && !m_currentDev.startsWith(kCablePrefix))
            m.addAction("Analyze Microphone...", [this] { onAnalyze(m_idx); });
    }
    m.addSeparator();
    const bool mono = m_shm->strip[m_idx].mono.load() != 0;
    QAction* ma = m.addAction("Mono", [this, mono] { m_shm->strip[m_idx].mono.store(mono ? 0 : 1); });
    ma->setCheckable(true); ma->setChecked(mono);
    const bool solo = m_shm->strip[m_idx].solo.load() != 0;
    QAction* sa = m.addAction("Solo", [this, solo] { m_shm->strip[m_idx].solo.store(solo ? 0 : 1); update(); });
    sa->setCheckable(true); sa->setChecked(solo);
    m.addAction("Reset to 0.0 dB", [this] { m_shm->strip[m_idx].gain_db.store(0.0f); update(); });
    m.addAction("Rename...", [this] {
        bool ok = false;
        const QString v = QInputDialog::getText(this, "Rename Source", "Name:",
                                                QLineEdit::Normal, cardTitle(), &ok);
        if (ok) { setLabel(m_shm, true, m_idx, v.trimmed()); update(); }
    });
    m.exec(e->globalPos());
}

// ===========================================================================
// FlowDestCard — right-column bus card with left port dot, LUFS badge & liquid bar
// ===========================================================================
class FlowDestCard : public QWidget {
public:
    FlowDestCard(Shared* shm, int bus, QWidget* parent)
        : QWidget(parent), m_shm(shm), m_bus(bus)
    {
        setMouseTracking(true);
        setMinimumHeight(94);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setWavePhase(double ph) { m_phase = ph; }
    void setMeterLevel(float lv, float peak) { m_level = lv; m_peak = peak; }
    void setSelectedStripRouted(bool r, const QColor& activeColor)
    {
        if (m_routedFromSel != r || m_routeCol != activeColor) {
            m_routedFromSel = r;
            m_routeCol = activeColor;
            update();
        }
    }
    void setSinks(const QVector<QPair<QString, QString>>& sinks, const QString& current)
    {
        m_sinks = sinks;
        m_currentDev = current;
        update();
    }

    QPoint portDotLocalPos() const { return QPoint(6, height() / 2); }
    bool   isRoutedFromSelected() const { return m_routedFromSel; }

    std::function<void(int)>                 onToggleRoute;
    std::function<void(int, bool)>           onHover;
    std::function<void(int)>                 onEq;
    std::function<void(int, const QString&)> onDevice;
    std::function<void(int)>                 onMonitorSpec;

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void enterEvent(QEnterEvent*) override { if (onHover) onHover(m_bus, true); }
    void leaveEvent(QEvent*) override { m_hoverDot = m_hoverBar = false; if (onHover) onHover(m_bus, false); update(); }

private:
    QRectF cardRect() const { return QRectF(8.5, 0.5, width() - 9.0, height() - 1.0); }
    QRectF dotHitRect() const { return QRectF(0, height() * 0.5 - 18, 24, 36); }
    QRectF barRect() const  { return QRectF(20.0, height() - 27.0, width() - 88.0, 15.0); }

    QString busTitle() const;
    QString busSub() const;

    Shared* m_shm = nullptr;
    int     m_bus = 0;
    double  m_phase = 0.0;
    float   m_level = 0.0f;
    float   m_peak = 0.0f;
    bool    m_routedFromSel = false;
    QColor  m_routeCol = QColor("#67e4b8");
    bool    m_dragging = false;
    bool    m_hoverDot = false;
    bool    m_hoverBar = false;
    QVector<QPair<QString, QString>> m_sinks;
    QString m_currentDev;
};

QString FlowDestCard::busTitle() const
{
    return labelFor(m_shm, false, m_bus, QString::fromUtf8(kFlowBusNames[m_bus]));
}

QString FlowDestCard::busSub() const
{
    if (m_bus >= kPhysBuses) return QStringLiteral("Virtual PipeWire Out");
    if (m_shm->bus[m_bus].prefader.load(std::memory_order_relaxed))
        return QStringLiteral("Pre-Fader \u00B7 Auto-Level");
    if (m_currentDev.isEmpty()) return QStringLiteral("No output device");
    for (const auto& s : m_sinks)
        if (s.first == m_currentDev) return s.second;
    return m_currentDev;
}

void FlowDestCard::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const Theme& t = theme();
    const QColor dim = dimOn(t, t.panel);
    const QColor acc = flowBusAccent(m_bus);
    const BusParams& bp = m_shm->bus[m_bus];
    const bool muted = bp.mute.load(std::memory_order_relaxed) != 0;

    const QRectF cr = cardRect();
    drawTranslucentGlassCard(p, cr, 16.0, m_routedFromSel ? m_routeCol : acc, m_routedFromSel, m_routedFromSel);

    // Icon square (reacts with subtle live glow when output is active)
    const QRectF iconBox(20, 12, 28, 28);
    if (m_level > 0.03f && !muted) {
        QRadialGradient ig(iconBox.center(), 20.0);
        QColor g0 = acc;
        g0.setAlpha(int(std::min(155.0f, m_level * 165.0f)));
        ig.setColorAt(0.0, g0);
        ig.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(ig);
        p.drawEllipse(iconBox.center(), 20.0, 20.0);
    }
    p.setPen(QPen(withAlpha(acc, muted ? 60 : (80 + int(m_level * 120))), 1.0));
    p.setBrush(withAlpha(t.well, t.dark ? 195 : 220));
    p.drawRoundedRect(iconBox, 9, 9);
    drawFlowIcon(p, m_bus, iconBox.adjusted(3, 3, -3, -3), t.dark ? acc : acc.darker(125), true);

    // Title + subtitle
    QFont tf = font();
    tf.setPixelSize(12.5);
    tf.setWeight(QFont::DemiBold);
    p.setFont(tf);
    QFontMetrics fmT(tf);
    const int titleW = std::max(40, int(cr.width() - 122));
    p.setPen(muted ? dim : t.text);
    p.drawText(QRectF(55, 11, titleW, 18), Qt::AlignVCenter | Qt::AlignLeft,
               fmT.elidedText(busTitle(), Qt::ElideRight, titleW));

    QFont sf = font();
    sf.setPixelSize(10.5);
    p.setFont(sf);
    QFontMetrics fmS(sf);
    p.setPen(dim);
    p.drawText(QRectF(55, 28, titleW + 16, 14), Qt::AlignVCenter | Qt::AlignLeft,
               fmS.elidedText(busSub(), Qt::ElideRight, titleW + 16));

    // Top-right LUFS pill badge (or MUTED if muted)
    const float lufs = m_shm->meters.bus_lufs_s[m_bus].load(std::memory_order_relaxed);
    const QString badgeTxt = muted
        ? QStringLiteral("MUTED")
        : (lufs > -69.5f ? QString::asprintf("%.1f LUFS", double(lufs)) : QStringLiteral("-- LUFS"));
    const QRectF lufsR(width() - 78, 12, 66, 22);
    p.setPen(QPen(muted ? withAlpha(t.mute, 175) : withAlpha(t.border, 120), 1.0));
    p.setBrush(muted ? withAlpha(t.mute, 215) : withAlpha(t.well, 205));
    p.drawRoundedRect(lufsR, 8, 8);
    QFont lf = font();
    lf.setPixelSize(9.8);
    lf.setWeight(QFont::DemiBold);
    p.setFont(lf);
    p.setPen(muted ? onFill(t.mute) : dim);
    p.drawText(lufsR, Qt::AlignCenter, badgeTxt);

    // Liquid horizontal fader bar + dB readout
    const float db = bp.gain_db.load(std::memory_order_relaxed);
    const QRectF br = barRect();
    drawHorizontalLiquidBar(p, br, dbToFrac(db), m_level, m_peak, m_phase + m_bus * 1.4,
                            acc.lighter(t.dark ? 120 : 112), acc, acc.darker(t.dark ? 130 : 118), muted, true);

    QFont dbf = font();
    dbf.setPixelSize(11);
    dbf.setWeight(QFont::DemiBold);
    p.setFont(dbf);
    p.setPen(t.text);
    p.drawText(QRectF(br.right() + 6, br.top() - 1, width() - br.right() - 18, br.height() + 2),
               Qt::AlignVCenter | Qt::AlignRight, QString::asprintf("%+.1f dB", double(db)));

    // Left-edge port dot (+ when hovered & unrouted so click-to-route is unmistakable)
    drawPortDot(p, QPointF(portDotLocalPos()), m_routedFromSel ? m_routeCol : acc,
                m_routedFromSel, m_hoverDot, true);
}

void FlowDestCard::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton) return;
    const QPointF pos = e->position();
    if (dotHitRect().contains(pos)) {
        if (onToggleRoute) onToggleRoute(m_bus);
        return;
    }
    if (barRect().adjusted(-4, -5, 4, 5).contains(pos)) {
        m_dragging = true;
        const double t = (pos.x() - barRect().left()) / std::max<double>(barRect().width(), 1.0);
        m_shm->bus[m_bus].gain_db.store(float(fracToDb(t)), std::memory_order_relaxed);
        update();
    }
}

void FlowDestCard::mouseMoveEvent(QMouseEvent* e)
{
    const QPointF pos = e->position();
    const bool hd = dotHitRect().contains(pos);
    const bool hb = barRect().adjusted(-4, -5, 4, 5).contains(pos);
    if (hd != m_hoverDot || hb != m_hoverBar) {
        m_hoverDot = hd;
        m_hoverBar = hb;
        setCursor(hd ? Qt::PointingHandCursor : (hb ? Qt::SizeHorCursor : Qt::ArrowCursor));
        update();
    }
    if (m_dragging) {
        const double t = (pos.x() - barRect().left()) / std::max<double>(barRect().width(), 1.0);
        m_shm->bus[m_bus].gain_db.store(float(fracToDb(t)), std::memory_order_relaxed);
        update();
    }
}

void FlowDestCard::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) m_dragging = false;
}

void FlowDestCard::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (barRect().adjusted(-4, -5, 4, 5).contains(e->position())) {
        m_shm->bus[m_bus].gain_db.store(0.0f, std::memory_order_relaxed);
        update();
        return;
    }
    if (e->position().y() < height() * 0.55) {
        bool ok = false;
        const QString v = QInputDialog::getText(this, "Rename Bus", "Name:",
                                                QLineEdit::Normal, busTitle(), &ok);
        if (ok) { setLabel(m_shm, false, m_bus, v.trimmed()); update(); }
    }
}

void FlowDestCard::wheelEvent(QWheelEvent* e)
{
    if (barRect().adjusted(-8, -8, 40, 8).contains(e->position())) {
        const float cur = m_shm->bus[m_bus].gain_db.load(std::memory_order_relaxed);
        const float step = (e->modifiers() & Qt::ControlModifier) ? 0.5f : 1.5f;
        m_shm->bus[m_bus].gain_db.store(std::clamp(cur + (e->angleDelta().y() >= 0 ? step : -step),
                                                   float(kMinDb), float(kMaxDb)),
                                        std::memory_order_relaxed);
        update();
        e->accept();
    }
}

void FlowDestCard::contextMenuEvent(QContextMenuEvent* e)
{
    QMenu m(this);
    m.addAction("Toggle Route from Selected Source", [this] {
        if (onToggleRoute) onToggleRoute(m_bus);
    });
    m.addAction("Show on Live Spectrum", [this] { if (onMonitorSpec) onMonitorSpec(m_bus); });
    m.addAction("12-Band Parametric EQ...", [this] { if (onEq) onEq(m_bus); });
    if (m_bus < kPhysBuses) {
        auto* dm = m.addMenu("Output Device");
        QAction* none = dm->addAction("(None)", [this] { if (onDevice) onDevice(m_bus, QString()); });
        none->setCheckable(true); none->setChecked(m_currentDev.isEmpty());
        dm->addSeparator();
        for (const auto& s : m_sinks) {
            QAction* a = dm->addAction(s.second, [this, id = s.first] { if (onDevice) onDevice(m_bus, id); });
            a->setCheckable(true); a->setChecked(s.first == m_currentDev);
        }
    }
    m.addSeparator();
    const bool muted = m_shm->bus[m_bus].mute.load() != 0;
    QAction* ma = m.addAction("Mute Bus", [this, muted] { m_shm->bus[m_bus].mute.store(muted ? 0 : 1); update(); });
    ma->setCheckable(true); ma->setChecked(muted);
    const bool mono = m_shm->bus[m_bus].mono.load() != 0;
    QAction* mo = m.addAction("Mono", [this, mono] { m_shm->bus[m_bus].mono.store(mono ? 0 : 1); update(); });
    mo->setCheckable(true); mo->setChecked(mono);
    m.addAction("Reset to 0.0 dB", [this] { m_shm->bus[m_bus].gain_db.store(0.0f); update(); });
    m.addAction("Rename...", [this] {
        bool ok = false;
        const QString v = QInputDialog::getText(this, "Rename Bus", "Name:",
                                                QLineEdit::Normal, busTitle(), &ok);
        if (ok) { setLabel(m_shm, false, m_bus, v.trimmed()); update(); }
    });
    m.exec(e->globalPos());
}

// ===========================================================================
// FlowPitchGraph — Live 64-bin FFT Spectrum + Pitch Lock / Audio Envelope Trace
// ===========================================================================
class FlowPitchGraph : public QWidget {
public:
    explicit FlowPitchGraph(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setMinimumHeight(148);
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        m_corrHist.fill(0.5, 144);
        m_errHist.fill(0.5, 144);
        m_envHist.fill(0.0, 144);
        m_specBins.fill(-90.0f);
    }

    void setSpectrumBins(const float bins[kSpecBins], const QString& monLabel,
                         const QColor& monCol, bool isPinned, float liveLv)
    {
        for (int i = 0; i < kSpecBins; ++i) m_specBins[i] = bins[i];
        m_monLabel = monLabel;
        m_monCol = monCol.isValid() ? monCol : QColor("#b78eff");
        m_pinned = isPinned;
        m_liveLv = liveLv;
    }

    void pushTelemetry(bool online, bool bypass, int tunePct, int scaleIdx,
                       double corrCents, double errCents, double inDb, double phase)
    {
        m_online = online;
        m_bypass = bypass;
        m_tunePct = tunePct;
        m_scaleIdx = scaleIdx;
        m_phase = phase;
        m_inDb = inDb;
        m_lastCorr = corrCents;

        // 1. Pitch trace history (flat on tonic when silent — zero fake wave)
        m_corrHist.pop_front();
        m_errHist.pop_front();
        if (online && !bypass && tunePct > 0 && inDb > -50.0) {
            const double normY = std::clamp(0.5 + corrCents / 90.0, 0.08, 0.92);
            const double rawY  = std::clamp(normY + errCents / 90.0, 0.06, 0.94);
            m_corrHist.push_back(m_corrHist.back() * 0.42 + normY * 0.58);
            m_errHist.push_back(m_errHist.back() * 0.42 + rawY * 0.58);
        } else {
            m_corrHist.push_back(m_corrHist.back() * 0.78 + 0.50 * 0.22);
            m_errHist.push_back(m_errHist.back() * 0.78 + 0.50 * 0.22);
        }

        // 2. Live audio signal envelope trace (reacts to whatever source/bus is monitored)
        m_envHist.pop_front();
        const double targetEnv = std::clamp(double(m_liveLv), 0.0, 1.0);
        const double blend = targetEnv > m_envHist.back() ? 0.60 : 0.24;
        m_envHist.push_back(m_envHist.back() * (1.0 - blend) + targetEnv * blend);
        update();
    }

    std::function<void()>               onStartVocal;
    std::function<void(const QPoint&)>  onPickSpecSource;
    std::function<void(int)>            onStepSpecSource;

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const bool hs = m_srcRect.contains(e->position());
        const bool hp = !m_online && m_pillRect.contains(e->position());
        if (hs != m_hoverSrc || hp != m_hoverPill) {
            m_hoverSrc = hs;
            m_hoverPill = hp;
            setCursor((hs || hp) ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton) {
            if (m_srcRect.contains(e->position())) {
                if (onPickSpecSource)
                    onPickSpecSource(mapToGlobal(QPoint(int(m_srcRect.left()), int(m_srcRect.bottom()) + 4)));
                return;
            }
            if (!m_online && m_pillRect.contains(e->position())) {
                if (onStartVocal) onStartVocal();
            }
        }
    }
    void wheelEvent(QWheelEvent* e) override
    {
        if (m_srcRect.contains(e->position()) && e->angleDelta().y() != 0) {
            if (onStepSpecSource) onStepSpecSource(e->angleDelta().y() > 0 ? -1 : 1);
            e->accept();
            return;
        }
        QWidget::wheelEvent(e);
    }
    void leaveEvent(QEvent*) override
    {
        if (m_hoverPill || m_hoverSrc) {
            m_hoverPill = false;
            m_hoverSrc = false;
            setCursor(Qt::ArrowCursor);
            update();
        }
    }

private:
    std::array<QString, 5> noteLabelsForScale(int scaleIdx) const;

    QVector<double>            m_corrHist;
    QVector<double>            m_errHist;
    QVector<double>            m_envHist;
    std::array<float, kSpecBins> m_specBins = {};
    QString m_monLabel;
    QColor  m_monCol = QColor("#b78eff");
    bool    m_pinned = false;
    float   m_liveLv = 0.0f;
    QRectF  m_srcRect;
    QRectF  m_pillRect;
    bool    m_hoverSrc = false;
    bool    m_hoverPill = false;
    bool    m_online = false;
    bool    m_bypass = false;
    int     m_tunePct = 78;
    int     m_scaleIdx = 13;
    double  m_phase = 0.0;
    double  m_inDb = -60.0;
    double  m_lastCorr = 0.0;
};

std::array<QString, 5> FlowPitchGraph::noteLabelsForScale(int scaleIdx) const
{
    if (scaleIdx <= 0 || scaleIdx > 24)
        return { QStringLiteral("C4"), QStringLiteral("D4"), QStringLiteral("E4"),
                 QStringLiteral("F4"), QStringLiteral("G4") };
    const int root = (scaleIdx - 1) % 12;
    const bool minor = scaleIdx > 12;
    const int iv[5] = { 0, 2, minor ? 3 : 4, 5, 7 };
    std::array<QString, 5> out;
    for (int i = 0; i < 5; ++i) {
        const int semi = root + iv[i];
        const int oct = 4 + (semi >= 12 ? 1 : 0);
        out[i] = QString::fromUtf8(kRootNames[semi % 12]) + QString::number(oct);
    }
    return out;
}

void FlowPitchGraph::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const Theme& t = theme();
    const QColor dimW = dimOn(t, t.well);
    const QColor cStart = flowStripPalette(0).core;
    const QColor cMid   = flowStripPalette(2).core;
    const QColor cEnd   = flowBusAccent(0);

    const QRectF box(0.5, 0.5, width() - 1.0, height() - 1.0);
    p.setPen(QPen(withAlpha(t.border, t.dark ? 95 : 155), 1.0));
    p.setBrush(withAlpha(t.well, t.dark ? 218 : 238));
    p.drawRoundedRect(box, 14, 14);

    const bool pitchMode = m_online && !m_bypass && m_tunePct > 0;
    const int scCount = int(sizeof(kFlowScales) / sizeof(kFlowScales[0]));
    const QString scaleTitle = (m_scaleIdx >= 0 && m_scaleIdx < scCount)
        ? QString::fromUtf8(kFlowScales[m_scaleIdx]).toUpper()
        : QStringLiteral("CHROMATIC");

    // Top-right Interactive Status Pill (compute first so selector pill fits cleanly)
    QFont cf = font();
    cf.setPixelSize(10.5);
    cf.setWeight(QFont::Medium);
    p.setFont(cf);
    const QFontMetrics fmP(cf);

    const auto notes = noteLabelsForScale(m_scaleIdx);
    QString pillTxt;
    QColor pillRim = t.accent;
    if (!m_online) {
        pillTxt = QStringLiteral("Start Vocal Chain");
        pillRim = m_hoverPill ? cStart : t.accent;
    } else if (m_bypass) {
        pillTxt = QStringLiteral("Dry A/B Bypass");
        pillRim = t.mute;
    } else if (m_tunePct <= 0) {
        pillTxt = QStringLiteral("Auto-Tune Off");
        pillRim = dimW;
    } else if (m_inDb > -48.0) {
        pillTxt = QString("Snapped %1 \u00B7 %2\u00A2")
                      .arg(notes[2])
                      .arg(QString::asprintf("%+.0f", m_lastCorr));
        pillRim = cMid;
    } else {
        pillTxt = QString("Locked \u00B7 %1").arg(notes[2]);
        pillRim = cEnd;
    }

    const int pillW = std::max(126, fmP.horizontalAdvance(pillTxt) + 22);
    m_pillRect = QRectF(width() - pillW - 12, 9, pillW, 24);
    p.setPen(QPen(withAlpha(pillRim, m_hoverPill ? 220 : 140), 1.0));
    p.setBrush(!m_online ? withAlpha(t.accent, m_hoverPill ? 68 : 34)
                         : withAlpha(t.panelAlt, 225));
    p.drawRoundedRect(m_pillRect, 12, 12);
    p.setPen(t.text);
    p.drawText(m_pillRect, Qt::AlignCenter, pillTxt);

    // Top-left Caption + Interactive Input/Output Source Selector Pill
    const QString capTxt = pitchMode
        ? QString("PITCH LOCK \u00B7 %1 SCALE").arg(scaleTitle)
        : QStringLiteral("LIVE SPECTRUM");
    const int capW = fmP.horizontalAdvance(capTxt);
    p.setPen(dimW);
    p.drawText(QRectF(14, 10, capW + 4, 22), Qt::AlignVCenter | Qt::AlignLeft, capTxt);

    const QString monText = m_monLabel.isEmpty() ? QStringLiteral("Main Mix") : m_monLabel;
    const QString srcTxt  = m_pinned ? monText : QString("Auto \u00B7 %1").arg(monText);
    const qreal srcX = 14 + capW + 10;
    const int maxSrcW = std::max(88, int(m_pillRect.left() - srcX - 10));
    const int srcW = std::clamp(fmP.horizontalAdvance(srcTxt) + 44, 88, maxSrcW);
    m_srcRect = QRectF(srcX, 9, srcW, 24);

    p.setPen(QPen(withAlpha(m_monCol, m_hoverSrc ? 205 : (m_pinned ? 140 : 68)), 1.0));
    p.setBrush(withAlpha(t.panelAlt, m_hoverSrc ? 238 : 214));
    p.drawRoundedRect(m_srcRect, 12, 12);

    const QPointF dotPos(m_srcRect.left() + 11.0, m_srcRect.center().y());
    QRadialGradient dg(dotPos, 6.5);
    dg.setColorAt(0.0, withAlpha(m_monCol, 190));
    dg.setColorAt(1.0, withAlpha(m_monCol, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(dg);
    p.drawEllipse(dotPos, 6.5, 6.5);
    p.setBrush(m_monCol);
    p.drawEllipse(dotPos, 3.2, 3.2);

    const qreal textLeft = m_srcRect.left() + 19.0;
    const qreal textW = std::max(10.0, m_srcRect.width() - 36.0);
    const QString elided = fmP.elidedText(srcTxt, Qt::ElideRight, int(textW));
    p.setPen(t.text);
    p.drawText(QRectF(textLeft, m_srcRect.top(), textW, m_srcRect.height()),
               Qt::AlignVCenter | Qt::AlignLeft, elided);

    const qreal ax = m_srcRect.right() - 11.0;
    const qreal ay = m_srcRect.center().y() - 1.5;
    QPainterPath tri;
    tri.moveTo(ax - 3.0, ay);
    tri.lineTo(ax + 3.0, ay);
    tri.lineTo(ax, ay + 3.8);
    tri.closeSubpath();
    p.setBrush(withAlpha(dimW, m_hoverSrc ? 245 : 195));
    p.drawPath(tri);

    // Plot geometry
    const qreal leftPad = pitchMode ? 44.0 : 14.0;
    const QRectF plot(leftPad, 40, width() - leftPad - 14.0, height() - (pitchMode ? 52 : 56));
    if (plot.width() < 24 || plot.height() < 24) return;

    // Gridlines
    QFont nf = font();
    nf.setPixelSize(10);
    if (pitchMode) {
        for (int i = 0; i < 5; ++i) {
            const double frac = double(i) / 4.0;
            const qreal y = plot.bottom() - frac * plot.height();
            p.setPen(QPen(withAlpha(t.text, i == 2 ? (t.dark ? 36 : 42) : (t.dark ? 16 : 20)), 1.0));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
            p.setFont(nf);
            p.setPen(i == 2 ? t.text : dimW);
            p.drawText(QRectF(10, y - 8, 28, 16), Qt::AlignVCenter | Qt::AlignRight, notes[i]);
        }
    } else {
        for (int i = 0; i < 4; ++i) {
            const double frac = double(i) / 3.0;
            const qreal y = plot.bottom() - frac * plot.height();
            p.setPen(QPen(withAlpha(t.text, i == 0 ? (t.dark ? 30 : 38) : (t.dark ? 14 : 18)), 1.0));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        }
    }

    // 1. Real-Time 64-Bin Liquid Spectrum Area & Top Crest
    bool hasSpec = false;
    {
        QPainterPath specArea, specLine;
        QVector<QPointF> pts;
        pts.reserve(kSpecBins);
        double peakBin = 0.0;
        for (int b = 0; b < kSpecBins; ++b) {
            const double norm = std::clamp((double(m_specBins[b]) + 84.0) / 76.0, 0.0, 1.0);
            peakBin = std::max(peakBin, norm);
            const double tt = double(b) / (kSpecBins - 1);
            pts.push_back(QPointF(plot.left() + tt * plot.width(),
                                  plot.bottom() - norm * (plot.height() * 0.88)));
        }
        specArea.moveTo(plot.left(), plot.bottom());
        specArea.lineTo(pts[0]);
        specLine.moveTo(pts[0]);
        for (int i = 0; i < kSpecBins - 1; ++i) {
            const QPointF mid = (pts[i] + pts[i + 1]) * 0.5;
            specArea.quadTo(pts[i], mid);
            specLine.quadTo(pts[i], mid);
        }
        specArea.lineTo(pts.last());
        specLine.lineTo(pts.last());
        specArea.lineTo(plot.right(), plot.bottom());
        specArea.closeSubpath();

        hasSpec = (peakBin > 0.015);
        if (hasSpec) {
            const int fillA = pitchMode ? 48 : (t.dark ? 88 : 108);
            const int edgeA = pitchMode ? 95 : 210;
            QLinearGradient specGrad(plot.topLeft(), plot.topRight());
            specGrad.setColorAt(0.0, withAlpha(cStart, fillA));
            specGrad.setColorAt(0.5, withAlpha(cMid, fillA));
            specGrad.setColorAt(1.0, withAlpha(cEnd, fillA));
            p.setPen(Qt::NoPen);
            p.setBrush(specGrad);
            p.drawPath(specArea);

            QLinearGradient specEdge(plot.topLeft(), plot.topRight());
            specEdge.setColorAt(0.0, withAlpha(cStart.lighter(t.dark ? 115 : 100), edgeA));
            specEdge.setColorAt(0.5, withAlpha(cMid.lighter(t.dark ? 115 : 100), edgeA));
            specEdge.setColorAt(1.0, withAlpha(cEnd.lighter(t.dark ? 115 : 100), edgeA));
            p.setBrush(Qt::NoBrush);
            if (!pitchMode) {
                p.save();
                p.setOpacity(0.28);
                p.setPen(QPen(QBrush(specEdge), 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.drawPath(specLine);
                p.restore();
            }
            p.setPen(QPen(QBrush(specEdge), pitchMode ? 1.2 : 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPath(specLine);
        }
        if (!pitchMode) {
            static const char* const freqLabels[5] = { "60 Hz", "250 Hz", "1 kHz", "4 kHz", "16 kHz" };
            static const double freqPos[5] = { 0.08, 0.28, 0.50, 0.72, 0.92 };
            QFont ff = font();
            ff.setPixelSize(9.5);
            p.setFont(ff);
            p.setPen(withAlpha(dimW, 185));
            for (int f = 0; f < 5; ++f) {
                const qreal fx = plot.left() + freqPos[f] * plot.width();
                p.drawText(QRectF(fx - 24.0, plot.bottom() + 2.0, 48.0, 12.0),
                           Qt::AlignCenter, QLatin1String(freqLabels[f]));
            }
        }
    }

    // 2. Foreground Trace (Real Pitch Lock when active, or fallback signal envelope if no FFT)
    bool hasEnvActivity = (m_liveLv > 0.01f);
    if (!pitchMode && !hasSpec && !hasEnvActivity) {
        for (double v : m_envHist) {
            if (v > 0.01) { hasEnvActivity = true; break; }
        }
    }
    if (pitchMode || (!hasSpec && hasEnvActivity)) {
        QPainterPath mainPath, rawPath, areaPath;
        const int n = pitchMode ? m_corrHist.size() : m_envHist.size();
        for (int i = 0; i < n; ++i) {
            const double tt = double(i) / std::max(1, n - 1);
            const qreal x = plot.left() + tt * plot.width();
            const double v = pitchMode ? m_corrHist[i] : (0.04 + m_envHist[i] * 0.84);
            const qreal sy = plot.bottom() - v * plot.height();
            const qreal ry = pitchMode ? (plot.bottom() - m_errHist[i] * plot.height()) : sy;
            if (i == 0) {
                mainPath.moveTo(x, sy);
                rawPath.moveTo(x, ry);
                areaPath.moveTo(x, plot.bottom());
                areaPath.lineTo(x, sy);
            } else {
                mainPath.lineTo(x, sy);
                rawPath.lineTo(x, ry);
                areaPath.lineTo(x, sy);
            }
        }
        areaPath.lineTo(plot.right(), plot.bottom());
        areaPath.closeSubpath();

        const bool anyLive = pitchMode || m_liveLv > 0.02f;
        QLinearGradient af(plot.topLeft(), plot.bottomLeft());
        af.setColorAt(0.0, withAlpha(cMid, anyLive ? 48 : 14));
        af.setColorAt(1.0, withAlpha(cEnd, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(af);
        p.drawPath(areaPath);

        if (pitchMode) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(withAlpha(dimW, 95), 1.2, Qt::DashLine));
            p.drawPath(rawPath);
        }

        QLinearGradient cg(plot.topLeft(), plot.topRight());
        cg.setColorAt(0.0, cStart);
        cg.setColorAt(0.45, cMid);
        cg.setColorAt(1.0, cEnd);

        p.save();
        p.setOpacity(anyLive ? 0.34 : 0.12);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QBrush(cg), 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(mainPath);
        p.restore();

        p.save();
        p.setOpacity(anyLive ? 1.0 : 0.42);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QBrush(cg), 2.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(mainPath);
        p.restore();

        const double tailVal = pitchMode ? m_corrHist.back() : (0.04 + m_envHist.back() * 0.84);
        const qreal endY = plot.bottom() - tailVal * plot.height();
        const QPointF orb(plot.right(), endY);
        QRadialGradient og(orb, anyLive ? 12.0 : 8.0);
        og.setColorAt(0.0, withAlpha(cEnd, anyLive ? 210 : 120));
        og.setColorAt(1.0, withAlpha(cEnd, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(og);
        p.drawEllipse(orb, anyLive ? 12.0 : 8.0, anyLive ? 12.0 : 8.0);
        p.setBrush(cEnd);
        p.setPen(QPen(t.dark ? Qt::white : t.text, 1.2));
        p.drawEllipse(orb, 4.0, 4.0);
    }
}

// ===========================================================================
// FlowRingDial — luminous 270° rotary ring inside translucent glass tile
// ===========================================================================
class FlowRingDial : public QWidget {
public:
    FlowRingDial(const QString& title, const QColor& accent, int defVal, QWidget* parent = nullptr)
        : QWidget(parent), m_title(title), m_accent(accent), m_value(defVal), m_default(defVal)
    {
        setFixedHeight(112);
        setMouseTracking(true);
        setCursor(Qt::SizeVerCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    int value() const { return m_value; }
    bool isDragging() const { return m_dragging; }
    void setAccent(const QColor& col) { m_accent = col; update(); }
    void setValue(int v)
    {
        v = std::clamp(v, 0, 100);
        if (v > 0) m_lastNonZero = v;
        if (m_value != v) { m_value = v; update(); }
    }

    std::function<void(int)> onChanged;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const Theme& t = theme();
        drawTranslucentGlassCard(p, QRectF(0.5, 0.5, width() - 1.0, height() - 1.0), 14.0,
                                 m_accent, m_hover || m_dragging, m_dragging);

        QFont tf = font();
        tf.setPixelSize(10);
        tf.setWeight(QFont::DemiBold);
        p.setFont(tf);
        p.setPen(dimOn(t, t.panel));
        p.drawText(QRectF(4, 7, width() - 8, 16), Qt::AlignCenter, m_title);

        const qreal dia = 46.0;
        const QRectF arcR(width() * 0.5 - dia * 0.5, 29.0, dia, dia);

        // Background track arc (-135° span 270°, Qt angles *16)
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(withAlpha(t.text, 28), 4.6, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(arcR, 225 * 16, -270 * 16);

        // Active colored arc + soft outer glow
        const double frac = m_value / 100.0;
        const int span16 = int(std::lround(-270.0 * 16.0 * frac));
        if (m_value > 0) {
            QColor bloom = m_accent; bloom.setAlpha(68);
            p.setPen(QPen(bloom, 9.0, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(arcR, 225 * 16, span16);

            p.setPen(QPen(m_accent, 4.6, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(arcR, 225 * 16, span16);
        }

        // Indicator needle from center
        const double angleRad = (225.0 - 270.0 * frac) * (M_PI / 180.0);
        const QPointF center = arcR.center();
        const QPointF tip(center.x() + std::cos(angleRad) * (dia * 0.34),
                          center.y() - std::sin(angleRad) * (dia * 0.34));
        p.setPen(QPen(withAlpha(t.text, 225), 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(center, tip);

        QFont vf = font();
        vf.setPixelSize(12);
        vf.setWeight(QFont::DemiBold);
        p.setFont(vf);
        p.setPen(t.text);
        p.drawText(QRectF(4, height() - 25, width() - 8, 18), Qt::AlignCenter,
                   m_value == 0 ? QStringLiteral("Off") : QString("%1%").arg(m_value));
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton) {
            m_dragging = true;
            m_startY = e->position().y();
            m_startVal = m_value;
            update();
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_dragging) {
            const double scale = (e->modifiers() & Qt::ControlModifier) ? 0.25 : 1.0;
            const int next = std::clamp(int(std::lround(m_startVal + (m_startY - e->position().y()) * 0.75 * scale)), 0, 100);
            if (next != m_value) {
                m_value = next;
                if (m_value > 0) m_lastNonZero = m_value;
                update();
                if (onChanged) onChanged(m_value);
            }
        }
    }
    void mouseReleaseEvent(QMouseEvent*) override { m_dragging = false; update(); }
    void enterEvent(QEnterEvent*) override { m_hover = true; update(); }
    void leaveEvent(QEvent*) override { m_hover = false; update(); }
    void mouseDoubleClickEvent(QMouseEvent*) override
    {
        const int next = (m_default == 0) ? (m_value > 0 ? 0 : m_lastNonZero) : m_default;
        setValue(next);
        if (onChanged) onChanged(m_value);
    }
    void wheelEvent(QWheelEvent* e) override
    {
        const int step = (e->modifiers() & Qt::ControlModifier) ? 1 : 4;
        const int next = std::clamp(m_value + (e->angleDelta().y() >= 0 ? step : -step), 0, 100);
        if (next != m_value) { setValue(next); if (onChanged) onChanged(m_value); }
        e->accept();
    }

private:
    QString m_title;
    QColor  m_accent;
    int     m_value = 0;
    int     m_default = 0;
    int     m_lastNonZero = 78;
    bool    m_dragging = false;
    bool    m_hover = false;
    double  m_startY = 0.0;
    int     m_startVal = 0;
};

// ===========================================================================
// FlowMeterBadge — compact IN / GATE / COMP / OUT telemetry micro-card
// ===========================================================================
class FlowMeterBadge : public QWidget {
public:
    FlowMeterBadge(const QString& label, const QColor& col, bool isGr, QWidget* parent = nullptr)
        : QWidget(parent), m_label(label), m_col(col), m_isGr(isGr), m_db(isGr ? 0.0 : -60.0)
    {
        setFixedHeight(44);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setDb(double db) { m_db = db; update(); }
    void setAccent(const QColor& col) { m_col = col; update(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const Theme& t = theme();
        drawTranslucentGlassCard(p, QRectF(0.5, 0.5, width() - 1.0, height() - 1.0), 11.0,
                                 m_col, false, false);

        QFont lf = font();
        lf.setPixelSize(10);
        lf.setWeight(QFont::DemiBold);
        p.setFont(lf);
        p.setPen(dimOn(t, t.panel));
        p.drawText(QRectF(10, 6, width() * 0.5, 16), Qt::AlignVCenter | Qt::AlignLeft, m_label);

        const QString val = m_isGr
            ? (std::fabs(m_db) < 0.05 ? QStringLiteral("0.0 dB") : QString::asprintf("-%.1f dB", std::fabs(m_db)))
            : (m_db <= -59.0 ? QStringLiteral("-- dB") : QString::asprintf("%.1f dB", m_db));
        p.setPen(t.text);
        p.drawText(QRectF(width() * 0.35, 6, width() * 0.65 - 10, 16), Qt::AlignVCenter | Qt::AlignRight, val);

        const QRectF track(10, height() - 13, width() - 20, 5);
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(t.well, 210));
        p.drawRoundedRect(track, 2.5, 2.5);

        const double frac = m_isGr
            ? std::clamp(std::fabs(m_db) / 14.0, 0.0, 1.0)
            : std::clamp((m_db + 60.0) / 60.0, 0.0, 1.0);
        if (frac > 0.02) {
            p.setBrush(m_col);
            p.drawRoundedRect(QRectF(track.left(), track.top(), frac * track.width(), track.height()), 2.5, 2.5);
        }
    }

private:
    QString m_label;
    QColor  m_col;
    bool    m_isGr = false;
    double  m_db = 0.0;
};

class ThreeDotsButton : public QPushButton {
public:
    explicit ThreeDotsButton(QWidget* parent = nullptr) : QPushButton(parent) {}
protected:
    void paintEvent(QPaintEvent* e) override
    {
        QPushButton::paintEvent(e);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(withAlpha(theme().text, 225));
        const qreal cy = height() * 0.5, cx = width() * 0.5;
        for (int i = -1; i <= 1; ++i)
            p.drawEllipse(QPointF(cx + i * 5.0, cy), 1.45, 1.45);
    }
};

// ===========================================================================
// FlowVocalCenterCard — center frosted glass Vocal Studio rack
// ===========================================================================
class FlowVocalCenterCard : public QWidget {
public:
    explicit FlowVocalCenterCard(QWidget* parent = nullptr);

    void setServiceState(bool running, bool busy);
    void refreshFromDaemon();
    void applyThemeStyles();
    void setShmAudio(const float bins[kSpecBins], const QString& monLabel,
                     const QColor& monCol, bool isPinned, float liveLv,
                     double shmInDb, double shmOutDb);
    void tickFrame(double dt, double phase);

    QPoint leftPortLocalPos() const  { return QPoint(6, int(height() * 0.62)); }
    QPoint rightPortLocalPos() const { return QPoint(width() - 6, int(height() * 0.62)); }

    QString activePreset() const { return m_activePreset; }
    QString shortScale() const;
    bool    isRunning() const { return m_running; }

    std::function<void()>               onOpenFullDialog;
    std::function<void()>               onStartVocal;
    std::function<void(const QPoint&)>  onPickSpecSource;
    std::function<void(int)>            onStepSpecSource;
    std::function<void(const QString&)> onToast;
    std::function<void(const QString&, const QString&, bool)> onSummaryChanged;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    void applyStateToUi(const QString& preset, const QJsonObject& vals,
                        const QString& channel, bool bypass);
    void schedulePushValues();
    void dispatchNext();
    void applyPreset(const QString& name);
    void pollMeters();
    void cycleChannel();
    void updatePresetPills(const QString& name);

    bool m_running = false;
    bool m_busy = false;
    bool m_updating = false;
    bool m_reqInFlight = false;
    bool m_hasPendingPush = false;
    bool m_meterInFlight = false;
    bool m_daemonOnline = false;
    bool m_bypass = false;
    double m_phase = 0.0;
    double m_shmInDb = -60.0;
    double m_shmOutDb = -60.0;
    double m_tInDb = -60.0;
    double m_tGateGr = 0.0;
    double m_tCompGr = 0.0;
    double m_tOutDb = -60.0;
    double m_tCorr = 0.0;
    double m_tErr = 0.0;
    int    m_tScaleIdx = 13;
    double m_sInDb = -60.0;
    double m_sGateGr = 0.0;
    double m_sCompGr = 0.0;
    double m_sOutDb = -60.0;

    QString     m_activePreset = "Studio Singing";
    QString     m_channel = "mix";
    QJsonObject m_values;

    QVector<QPair<QString, QPushButton*>> m_presetBtns;
    QLabel*         m_titleLbl = nullptr;
    QLabel*         m_subLbl = nullptr;
    QPushButton*    m_moreBtn = nullptr;
    FlowPitchGraph* m_graph = nullptr;
    FlowMeterBadge* m_mIn = nullptr;
    FlowMeterBadge* m_mGate = nullptr;
    FlowMeterBadge* m_mComp = nullptr;
    FlowMeterBadge* m_mOut = nullptr;
    FlowRingDial*   m_dWarm = nullptr;
    FlowRingDial*   m_dClarity = nullptr;
    FlowRingDial*   m_dReverb = nullptr;
    FlowRingDial*   m_dTune = nullptr;
    QComboBox*      m_scaleCombo = nullptr;
    QPushButton*    m_chanBtn = nullptr;
    QPushButton*    m_bypassBtn = nullptr;
    QPushButton*    m_allBtn = nullptr;

    QTimer* m_pushTimer = nullptr;
    QTimer* m_meterTimer = nullptr;
};

FlowVocalCenterCard::FlowVocalCenterCard(QWidget* parent)
    : QWidget(parent)
{
    setObjectName("flowVocalCenter");
    setMinimumWidth(470);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 18, 24, 18);
    root->setSpacing(12);

    // Header: Vocal Studio title + 4 Preset Pills + Full Menu
    auto* top = new QHBoxLayout;
    top->setSpacing(5);
    auto* titleCol = new QVBoxLayout;
    titleCol->setSpacing(1);
    m_titleLbl = new QLabel("Vocal Studio");
    m_titleLbl->setMinimumWidth(110);
    m_subLbl = new QLabel("Cable 2 \u00B7 LV2 Rack");
    m_subLbl->setMinimumWidth(110);
    titleCol->addWidget(m_titleLbl);
    titleCol->addWidget(m_subLbl);
    top->addLayout(titleCol);
    top->addStretch(1);

    const QList<QPair<QString, QString>> pills = {
        { QStringLiteral("Studio Singing"),   QStringLiteral("Studio Singing") },
        { QStringLiteral("Tuned Pop"),        QStringLiteral("Tuned Pop") },
        { QStringLiteral("Lush Ballad"),      QStringLiteral("Ballad") },
        { QStringLiteral("Broadcast / Talk"), QStringLiteral("Broadcast") },
    };
    for (const auto& pp : pills) {
        auto* btn = new QPushButton(pp.second);
        btn->setFixedHeight(27);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(pp.first);
        connect(btn, &QPushButton::clicked, this, [this, target = pp.first] { applyPreset(target); });
        m_presetBtns.push_back({ pp.first, btn });
        top->addWidget(btn);
    }
    m_moreBtn = new ThreeDotsButton(this);
    m_moreBtn->setFixedSize(27, 27);
    m_moreBtn->setFocusPolicy(Qt::NoFocus);
    m_moreBtn->setCursor(Qt::PointingHandCursor);
    m_moreBtn->setToolTip("All vocal presets");
    connect(m_moreBtn, &QPushButton::clicked, this, [this] {
        QMenu m(this);
        for (const QString& n : allVocalPresetNamesOffline()) {
            QAction* a = m.addAction(n, [this, n] { applyPreset(n); });
            a->setCheckable(true);
            a->setChecked(n.compare(m_activePreset, Qt::CaseInsensitive) == 0);
        }
        m.exec(m_moreBtn->mapToGlobal(QPoint(0, m_moreBtn->height() + 4)));
    });
    top->addWidget(m_moreBtn);
    root->addLayout(top);

    // Live Pitch Lock & 64-bin Spectrum Trace
    m_graph = new FlowPitchGraph(this);
    m_graph->onStartVocal     = [this] { if (onStartVocal) onStartVocal(); };
    m_graph->onPickSpecSource = [this](const QPoint& gpos) { if (onPickSpecSource) onPickSpecSource(gpos); };
    m_graph->onStepSpecSource = [this](int delta) { if (onStepSpecSource) onStepSpecSource(delta); };
    root->addWidget(m_graph, 1);

    // Telemetry Bar (IN, GATE, COMP, OUT)
    auto* mRow = new QHBoxLayout;
    mRow->setSpacing(8);
    m_mIn   = new FlowMeterBadge("IN",   QColor("#67e4b8"), false, this);
    m_mGate = new FlowMeterBadge("GATE", QColor("#66c4ff"), true,  this);
    m_mComp = new FlowMeterBadge("COMP", QColor("#f6c453"), true,  this);
    m_mOut  = new FlowMeterBadge("OUT",  QColor("#ff896d"), false, this);
    mRow->addWidget(m_mIn, 1);
    mRow->addWidget(m_mGate, 1);
    mRow->addWidget(m_mComp, 1);
    mRow->addWidget(m_mOut, 1);
    root->addLayout(mRow);

    // 4 Luminous Ring Dials (WARMTH, CLARITY, REVERB, AUTO-TUNE)
    auto* dRow = new QHBoxLayout;
    dRow->setSpacing(10);
    m_dWarm    = new FlowRingDial("WARMTH",    QColor("#ff8c6e"), 48, this);
    m_dClarity = new FlowRingDial("CLARITY",   QColor("#f6c453"), 68, this);
    m_dReverb  = new FlowRingDial("REVERB",    QColor("#63e6b5"), 42, this);
    m_dTune    = new FlowRingDial("AUTO-TUNE", QColor("#b78eff"), 0,  this);

    auto hookDial = [this](FlowRingDial* d, const char* key) {
        d->onChanged = [this, key](int v) {
            if (m_updating) return;
            m_values[QString::fromUtf8(key)] = double(v);
            schedulePushValues();
        };
    };
    hookDial(m_dWarm, "warmth");
    hookDial(m_dClarity, "clarity");
    hookDial(m_dReverb, "reverb");
    hookDial(m_dTune, "autotune");

    dRow->addWidget(m_dWarm, 1);
    dRow->addWidget(m_dClarity, 1);
    dRow->addWidget(m_dReverb, 1);
    dRow->addWidget(m_dTune, 1);
    root->addLayout(dRow);

    // Bottom Row: Key combo, Input channel, Dry Compare (A/B), All Controls
    auto* bot = new QHBoxLayout;
    bot->setSpacing(8);

    m_scaleCombo = new QComboBox(this);
    for (int i = 0; i < int(sizeof(kFlowScales) / sizeof(kFlowScales[0])); ++i)
        m_scaleCombo->addItem(QString("Key: %1").arg(kFlowScales[i]), i);
    connect(m_scaleCombo, &QComboBox::currentIndexChanged, this, [this](int) {
        if (m_updating) return;
        m_values["scale"] = m_scaleCombo->currentData().toInt();
        schedulePushValues();
        if (onSummaryChanged) onSummaryChanged(m_activePreset, shortScale(), m_running);
    });
    bot->addWidget(m_scaleCombo, 1);

    m_chanBtn = new QPushButton("Input: Mix", this);
    m_chanBtn->setFixedHeight(30);
    m_chanBtn->setFocusPolicy(Qt::NoFocus);
    m_chanBtn->setCursor(Qt::PointingHandCursor);
    m_chanBtn->setToolTip("Click to cycle Mix / Ch 1 (L) / Ch 2 (R)");
    connect(m_chanBtn, &QPushButton::clicked, this, &FlowVocalCenterCard::cycleChannel);
    bot->addWidget(m_chanBtn);

    m_bypassBtn = new QPushButton("Dry Compare (A/B)", this);
    m_bypassBtn->setObjectName("dryBtn");
    m_bypassBtn->setFixedHeight(30);
    m_bypassBtn->setFocusPolicy(Qt::NoFocus);
    m_bypassBtn->setCursor(Qt::PointingHandCursor);
    connect(m_bypassBtn, &QPushButton::clicked, this, [this] {
        const bool next = !m_bypass;
        sendFlowVocalAsync(QJsonObject{{"cmd", "bypass"}, {"enabled", next}}, this,
                           [this, next](bool ok, const QJsonObject& resp, const QString&) {
            if (ok) {
                m_bypass = resp.value("bypass").toBool(next);
                restyle(m_bypassBtn, "checked", m_bypass);
                m_bypassBtn->setText(m_bypass ? QStringLiteral("DRY ACTIVE (A/B)")
                                              : QStringLiteral("Dry Compare (A/B)"));
            }
        });
    });
    bot->addWidget(m_bypassBtn);

    m_allBtn = new QPushButton("All Controls \u2026", this);
    m_allBtn->setFixedHeight(30);
    m_allBtn->setFocusPolicy(Qt::NoFocus);
    m_allBtn->setCursor(Qt::PointingHandCursor);
    connect(m_allBtn, &QPushButton::clicked, this, [this] {
        if (onOpenFullDialog) onOpenFullDialog();
    });
    bot->addWidget(m_allBtn);
    root->addLayout(bot);

    m_pushTimer = new QTimer(this);
    m_pushTimer->setSingleShot(true);
    connect(m_pushTimer, &QTimer::timeout, this, [this] {
        m_hasPendingPush = true;
        dispatchNext();
    });

    m_meterTimer = new QTimer(this);
    m_meterTimer->setInterval(40);
    connect(m_meterTimer, &QTimer::timeout, this, &FlowVocalCenterCard::pollMeters);
    m_meterTimer->start();

    const QJsonObject off = readOfflineVocal();
    applyStateToUi(off.value("preset").toString("Studio Singing"),
                   off.value("values").toObject(),
                   off.value("input_channel").toString("mix"),
                   false);
    applyThemeStyles();
    refreshFromDaemon();
}

void FlowVocalCenterCard::applyThemeStyles()
{
    const Theme& t = theme();
    const QColor dim = dimOn(t, t.panel);
    const QColor cWarm = flowStripPalette(0).core;
    const QColor cClar = flowStripPalette(5).core;
    const QColor cRev  = flowBusAccent(0);
    const QColor cTune = flowStripPalette(2).core;
    const QColor btnBg  = withAlpha(t.panelAlt, t.dark ? 195 : 225);
    const QColor btnHov = bbcolor::nudge(t.panelAlt, t.dark ? 6.0 : -4.0);
    const QColor onAct  = onFill(cTune);
    const QColor onMute = onFill(t.mute);

    setStyleSheet(QString(R"(
        #flowVocalCenter QPushButton {
            background: %1;
            color: %2;
            border: 1px solid %3;
            border-radius: 13px;
            padding: 4px 10px;
            font-size: 11px;
            font-weight: 500;
            outline: none;
        }
        #flowVocalCenter QPushButton:focus { outline: none; }
        #flowVocalCenter QPushButton:hover { background: %4; }
        #flowVocalCenter QPushButton[active="true"] {
            background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                        stop:0 %5, stop:0.55 %6, stop:1 %7);
            color: %8;
            border-color: %9;
            font-weight: 600;
        }
        #flowVocalCenter QPushButton#dryBtn[checked="true"] {
            background: %10;
            color: %11;
            border-color: %10;
        }
        #flowVocalCenter QComboBox {
            background: %12;
            color: %2;
            border: 1px solid %3;
            border-radius: 11px;
            padding: 4px 12px;
            font-size: 11px;
            min-height: 24px;
        }
        #flowVocalCenter QComboBox::drop-down { border: none; width: 18px; }
        #flowVocalCenter QComboBox QAbstractItemView {
            background: %13;
            color: %2;
            border: 1px solid %3;
            selection-background-color: %7;
            selection-color: %8;
        }
    )")
        .arg(btnBg.name(QColor::HexArgb),
             t.text.name(QColor::HexRgb),
             withAlpha(t.border, t.dark ? 150 : 200).name(QColor::HexArgb),
             btnHov.name(QColor::HexRgb),
             cWarm.name(QColor::HexRgb),
             bbcolor::mix(cWarm, cTune, 0.5).name(QColor::HexRgb),
             cTune.name(QColor::HexRgb),
             onAct.name(QColor::HexRgb),
             withAlpha(t.text, 160).name(QColor::HexArgb),
             t.mute.name(QColor::HexRgb),
             onMute.name(QColor::HexRgb),
             withAlpha(t.well, 225).name(QColor::HexArgb),
             t.panelAlt.name(QColor::HexRgb)));

    if (m_titleLbl) {
        m_titleLbl->setStyleSheet(QString("color: %1; font-size: 15.5px; font-weight: 600; background: transparent;")
                                      .arg(t.text.name(QColor::HexRgb)));
    }
    if (m_subLbl) {
        m_subLbl->setStyleSheet(QString("color: %1; font-size: 10.5px; background: transparent;")
                                    .arg(dim.name(QColor::HexRgb)));
    }
    if (m_mIn)   m_mIn->setAccent(cRev);
    if (m_mGate) m_mGate->setAccent(flowBusAccent(1));
    if (m_mComp) m_mComp->setAccent(cClar);
    if (m_mOut)  m_mOut->setAccent(cWarm);
    if (m_dWarm)    m_dWarm->setAccent(cWarm);
    if (m_dClarity) m_dClarity->setAccent(cClar);
    if (m_dReverb)  m_dReverb->setAccent(cRev);
    if (m_dTune)    m_dTune->setAccent(cTune);
    update();
}

QString FlowVocalCenterCard::shortScale() const
{
    const int idx = m_scaleCombo ? m_scaleCombo->currentData().toInt() : 0;
    const int count = int(sizeof(kShortScale) / sizeof(kShortScale[0]));
    return (idx >= 0 && idx < count) ? QString::fromUtf8(kShortScale[idx]) : QStringLiteral("Chrom");
}

void FlowVocalCenterCard::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor cLeft  = flowStripPalette(0).core;
    const QColor cRight = flowStripPalette(2).core;
    const QRectF card(8.5, 0.5, width() - 17.0, height() - 1.0);
    drawTranslucentGlassCard(p, card, 22.0, cRight, true, m_running);

    // Subtle ambient top-left inner glass tint
    QPainterPath cp; cp.addRoundedRect(card, 22, 22);
    p.save(); p.setClipPath(cp);
    QRadialGradient tl(card.topLeft(), card.width() * 0.65);
    tl.setColorAt(0.0, withAlpha(cLeft, theme().dark ? 24 : 32));
    tl.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(card, tl);
    p.restore();

    drawPortDot(p, QPointF(leftPortLocalPos()),  cLeft,  m_running || m_daemonOnline, false);
    drawPortDot(p, QPointF(rightPortLocalPos()), cRight, m_running || m_daemonOnline, false);
}

void FlowVocalCenterCard::setServiceState(bool running, bool busy)
{
    const bool becameLive = running && !m_running;
    m_running = running;
    m_busy = busy;
    if (becameLive) refreshFromDaemon();
    update();
    if (onSummaryChanged) onSummaryChanged(m_activePreset, shortScale(), m_running);
}

void FlowVocalCenterCard::setShmAudio(const float bins[kSpecBins], const QString& monLabel,
                                        const QColor& monCol, bool isPinned, float liveLv,
                                        double shmInDb, double shmOutDb)
{
    m_shmInDb = shmInDb;
    m_shmOutDb = shmOutDb;
    if (m_graph) m_graph->setSpectrumBins(bins, monLabel, monCol, isPinned, liveLv);
}

void FlowVocalCenterCard::tickFrame(double dt, double phase)
{
    m_phase = phase;
    const double targetIn  = m_daemonOnline ? m_tInDb  : m_shmInDb;
    const double targetOut = m_daemonOnline ? m_tOutDb : m_shmOutDb;
    const double targetG   = m_daemonOnline ? m_tGateGr : 0.0;
    const double targetC   = m_daemonOnline ? m_tCompGr : 0.0;

    const double alpha = 1.0 - std::exp(-dt * 20.0);
    m_sInDb   += (targetIn  - m_sInDb)   * alpha;
    m_sGateGr += (targetG   - m_sGateGr) * alpha;
    m_sCompGr += (targetC   - m_sCompGr) * alpha;
    m_sOutDb  += (targetOut - m_sOutDb)  * alpha;

    if (m_mIn)   m_mIn->setDb(m_sInDb);
    if (m_mGate) m_mGate->setDb(m_sGateGr);
    if (m_mComp) m_mComp->setDb(m_sCompGr);
    if (m_mOut)  m_mOut->setDb(m_sOutDb);

    if (m_graph) {
        const int sc = m_daemonOnline ? m_tScaleIdx : m_scaleCombo->currentData().toInt();
        m_graph->pushTelemetry(m_daemonOnline || m_running, m_bypass, m_dTune->value(),
                               sc, m_tCorr, m_tErr, m_tInDb, m_phase);
    }
}

void FlowVocalCenterCard::updatePresetPills(const QString& name)
{
    for (const auto& pair : m_presetBtns) {
        const bool match = pair.first.compare(name, Qt::CaseInsensitive) == 0;
        restyle(pair.second, "active", match);
    }
}

void FlowVocalCenterCard::applyStateToUi(const QString& preset, const QJsonObject& vals,
                                         const QString& channel, bool bypass)
{
    m_updating = true;
    m_activePreset = preset;
    m_values = vals;
    m_bypass = bypass;
    if (!channel.isEmpty()) m_channel = channel;

    if (!m_dWarm->isDragging())    m_dWarm->setValue(int(std::lround(vals.value("warmth").toDouble(48.0))));
    if (!m_dClarity->isDragging()) m_dClarity->setValue(int(std::lround(vals.value("clarity").toDouble(68.0))));
    if (!m_dReverb->isDragging())  m_dReverb->setValue(int(std::lround(vals.value("reverb").toDouble(42.0))));
    if (!m_dTune->isDragging())    m_dTune->setValue(int(std::lround(vals.value("autotune").toDouble(78.0))));

    {
        QSignalBlocker b(m_scaleCombo);
        const int idx = m_scaleCombo->findData(vals.value("scale").toInt(0));
        m_scaleCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_chanBtn) {
        if (m_channel == QLatin1String("left")) m_chanBtn->setText(QStringLiteral("Input: Ch 1 (L)"));
        else if (m_channel == QLatin1String("right")) m_chanBtn->setText(QStringLiteral("Input: Ch 2 (R)"));
        else m_chanBtn->setText(QStringLiteral("Input: Mix"));
    }
    if (m_bypassBtn) {
        m_bypassBtn->setEnabled(m_daemonOnline);
        restyle(m_bypassBtn, "checked", bypass);
        m_bypassBtn->setText(bypass ? QStringLiteral("DRY ACTIVE (A/B)")
                                    : QStringLiteral("Dry Compare (A/B)"));
    }
    updatePresetPills(preset);
    if (m_graph) {
        m_graph->pushTelemetry(m_running || m_daemonOnline, bypass, m_dTune->value(),
                               m_scaleCombo->currentData().toInt(), 0.0, 0.0, -60.0, m_phase);
    }
    if (onSummaryChanged) onSummaryChanged(m_activePreset, shortScale(), m_running);
    m_updating = false;
}

void FlowVocalCenterCard::refreshFromDaemon()
{
    sendFlowVocalAsync(QJsonObject{{"cmd", "get"}}, this,
                       [this](bool ok, const QJsonObject& resp, const QString&) {
        m_daemonOnline = ok;
        if (ok) {
            const QJsonObject st = resp.value("state").toObject();
            applyStateToUi(st.value("preset").toString("Studio Singing"),
                           st.value("values").toObject(),
                           st.value("input_channel").toString("mix"),
                           resp.value("bypass").toBool(false));
        } else {
            const QJsonObject off = readOfflineVocal();
            applyStateToUi(off.value("preset").toString("Studio Singing"),
                           off.value("values").toObject(),
                           off.value("input_channel").toString("mix"),
                           false);
        }
    });
}

void FlowVocalCenterCard::schedulePushValues()
{
    if (m_pushTimer) m_pushTimer->start(35);
}

void FlowVocalCenterCard::dispatchNext()
{
    if (m_reqInFlight || !m_hasPendingPush) return;
    m_hasPendingPush = false;
    m_reqInFlight = true;

    const QJsonObject payload = m_values;
    sendFlowVocalAsync(QJsonObject{{"cmd", "set"}, {"values", payload}}, this,
                       [this, payload](bool ok, const QJsonObject& resp, const QString&) {
        m_reqInFlight = false;
        if (ok) {
            m_daemonOnline = true;
            m_activePreset = resp.value("state").toObject().value("preset").toString("Custom");
            updatePresetPills(m_activePreset);
            if (onSummaryChanged) onSummaryChanged(m_activePreset, shortScale(), m_running);
        } else {
            QJsonObject st = readOfflineVocal();
            st["preset"] = QStringLiteral("Custom");
            st["values"] = payload;
            writeOfflineVocal(st);
            m_activePreset = QStringLiteral("Custom");
            updatePresetPills(m_activePreset);
            if (onSummaryChanged) onSummaryChanged(m_activePreset, shortScale(), m_running);
        }
        if (m_hasPendingPush) dispatchNext();
    });
}

void FlowVocalCenterCard::applyPreset(const QString& name)
{
    sendFlowVocalAsync(QJsonObject{{"cmd", "preset"}, {"name", name}}, this,
                       [this, name](bool ok, const QJsonObject& resp, const QString& err) {
        if (ok) {
            m_daemonOnline = true;
            const QJsonObject st = resp.value("state").toObject();
            applyStateToUi(st.value("preset").toString(name),
                           st.value("values").toObject(),
                           st.value("input_channel").toString(m_channel),
                           resp.value("bypass").toBool(false));
            if (onToast) onToast(QString("Vocal preset: %1").arg(name));
        } else if (onToast) {
            onToast(QString("Vocal chain offline (%1)").arg(err));
        }
    });
}

void FlowVocalCenterCard::cycleChannel()
{
    const QString next = (m_channel == QLatin1String("mix"))
        ? QStringLiteral("left")
        : (m_channel == QLatin1String("left") ? QStringLiteral("right") : QStringLiteral("mix"));
    m_channel = next;
    applyStateToUi(m_activePreset, m_values, next, m_bypass);
    sendFlowVocalAsync(QJsonObject{{"cmd", "set_channel"}, {"channel", next}}, this,
                       [this, next](bool ok, const QJsonObject&, const QString&) {
        if (!ok) {
            QJsonObject st = readOfflineVocal();
            st["input_channel"] = next;
            writeOfflineVocal(st);
        }
        if (onToast) onToast(QString("Vocal mic input: %1").arg(m_chanBtn->text()));
    });
}

void FlowVocalCenterCard::pollMeters()
{
    if (!isVisible() || m_meterInFlight) return;
    if (!m_running && !m_daemonOnline) return;
    m_meterInFlight = true;
    sendFlowVocalAsync(QJsonObject{{"cmd", "meters"}}, this,
                       [this](bool ok, const QJsonObject& resp, const QString&) {
        m_meterInFlight = false;
        m_daemonOnline = ok;
        if (m_bypassBtn) m_bypassBtn->setEnabled(ok);
        if (!ok) {
            m_tInDb = -60.0; m_tGateGr = 0.0; m_tCompGr = 0.0; m_tOutDb = -60.0;
            m_tCorr = 0.0; m_tErr = 0.0;
            return;
        }
        const QJsonObject m = resp.value("meters").toObject();
        m_bypass  = resp.value("bypass").toBool(false);
        m_tInDb   = m.value("in_db").toDouble(-60.0);
        m_tGateGr = m.value("gate_gr").toDouble(0.0);
        m_tCompGr = m.value("comp_gr").toDouble(0.0);
        m_tOutDb  = m.value("out_db").toDouble(-60.0);
        m_tCorr   = m.value("pitch_corr_cents").toDouble(0.0);
        m_tErr    = m.value("pitch_err_cents").toDouble(0.0);
        m_tScaleIdx = m.value("scale").toInt(m_scaleCombo->currentData().toInt());
    }, 200);
}

// ===========================================================================
// FlowStageWidget — orchestrates columns & paints glowing bezier ribbons
// ===========================================================================
FlowStageWidget::FlowStageWidget(Shared* shm, QWidget* parent)
    : QWidget(parent), m_shm(shm)
{
    std::fill(std::begin(m_smoothBins), std::end(m_smoothBins), -90.0f);
    m_pinnedSpecSrc = std::clamp(
        QSettings("betterbanana", "betterbanana").value("flow/specSource", kSpecNone).toInt(),
        kSpecNone, kSpecSourceCount - 1);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(20, 14, 20, 22);
    root->setSpacing(50);

    auto makeColHeader = [this](const QString& txt, Qt::Alignment align) {
        auto* l = new QLabel(txt);
        l->setAlignment(align);
        m_colHeaders.push_back(l);
        return l;
    };

    // --- Left Column: Sources -----------------------------------------------
    auto* leftCol = new QVBoxLayout;
    leftCol->setSpacing(8);
    leftCol->addWidget(makeColHeader("SOURCES \u00B7 DRAG BAR TO MIX", Qt::AlignLeft));
    for (int i = 0; i < kStrips; ++i) {
        auto* card = new FlowSourceCard(m_shm, i, this);
        card->setSelected(i == m_selectedStrip);
        card->onSelect = [this](int idx) { selectStrip(idx); };
        card->onHover  = [this](int idx, bool entered) { setHoveredStrip(entered ? idx : -1); };
        card->onRouteChanged = [this] { syncFromShm(); };
        card->onPortDragStart = [this](int idx, const QPointF& gpos) { beginCableDrag(idx, gpos); };
        card->onPortDragMove  = [this](const QPointF& gpos) { moveCableDrag(gpos); };
        card->onPortDragEnd   = [this](const QPointF& gpos) { endCableDrag(gpos); };
        card->onEq     = [this](int idx) { emit stripEqRequested(idx); };
        card->onFx     = [this](int idx) { emit stripFxRequested(idx); };
        card->onDevice = [this](int idx, const QString& id) { emit stripDeviceChanged(idx, id); };
        card->onAnalyze = [this](int idx) { emit stripAnalyzeRequested(idx); };
        card->onMonitorSpec = [this](int idx) { setPinnedSpecSource(spec_strip_src(idx)); };
        m_sources.push_back(card);
        leftCol->addWidget(card, 1);
    }
    root->addLayout(leftCol, 25);

    // --- Center Column: Vocal Studio + bottom gutter for routing rails ------
    auto* midCol = new QVBoxLayout;
    midCol->setSpacing(8);
    midCol->addWidget(makeColHeader("CENTER STAGE \u00B7 LIVE VOICE PROCESSING", Qt::AlignCenter));
    m_center = new FlowVocalCenterCard(this);
    m_center->onOpenFullDialog = [this] { emit openFullVocalDialogRequested(); };
    m_center->onStartVocal     = [this] { emit toggleVocalRequested(true); };
    m_center->onPickSpecSource = [this](const QPoint& gpos) { openSpectrumSourceMenu(gpos); };
    m_center->onStepSpecSource = [this](int delta) { stepPinnedSpecSource(delta); };
    m_center->onToast = [this](const QString& t) { emit statusMessage(t, 3000); };
    m_center->onSummaryChanged = [this](const QString& p, const QString& s, bool r) {
        emit vocalBadgeChanged(p, s, r);
    };
    midCol->addWidget(m_center, 1);
    midCol->addSpacing(42); // dedicated non-overlapping lanes below Center Stage
    root->addLayout(midCol, 52);

    // --- Right Column: Destinations -----------------------------------------
    auto* rightCol = new QVBoxLayout;
    rightCol->setSpacing(8);
    rightCol->addWidget(makeColHeader("DESTINATIONS \u00B7 CLICK DOT OR DRAG CABLE", Qt::AlignRight));
    for (int b = 0; b < kBuses; ++b) {
        auto* card = new FlowDestCard(m_shm, b, this);
        card->onToggleRoute = [this](int bus) { toggleRouteForSelected(bus); };
        card->onHover       = [this](int bus, bool entered) { setHoveredBus(entered ? bus : -1); };
        card->onEq          = [this](int bus) { emit busEqRequested(bus); };
        card->onDevice      = [this](int bus, const QString& id) { emit busDeviceChanged(bus, id); };
        card->onMonitorSpec = [this](int bus) { setPinnedSpecSource(spec_bus_src(bus)); };
        m_dests.push_back(card);
        rightCol->addWidget(card, 1);
    }
    root->addLayout(rightCol, 25);

    applyThemeStyles();
    syncFromShm();
    m_frameClock.start();
}

void FlowStageWidget::applyThemeStyles()
{
    const Theme& t = theme();
    const QColor dim = dimOn(t, t.bg);
    const QString hdrCss = QString(
        "color: %1; font-size: 10px; font-weight: 600; "
        "letter-spacing: 0.8px; background: transparent; padding-bottom: 2px;")
        .arg(withAlpha(dim, 215).name(QColor::HexArgb));
    for (QLabel* l : m_colHeaders)
        if (l) l->setStyleSheet(hdrCss);
    if (m_center) m_center->applyThemeStyles();
    for (auto* s : m_sources) if (s) s->update();
    for (auto* d : m_dests)   if (d) d->update();
    update();
}

FlowStageWidget::~FlowStageWidget()
{
    releaseOwnedSpec();
}

void FlowStageWidget::hideEvent(QHideEvent* e)
{
    releaseOwnedSpec();
    QWidget::hideEvent(e);
}

void FlowStageWidget::releaseOwnedSpec()
{
    if (m_ownedSpecSrc != kSpecNone && m_shm) {
        int expected = m_ownedSpecSrc;
        m_shm->spec.source.compare_exchange_strong(expected, kSpecNone, std::memory_order_relaxed);
    }
    m_ownedSpecSrc = kSpecNone;
}

void FlowStageWidget::setPinnedSpecSource(int specSrc)
{
    specSrc = std::clamp(specSrc, kSpecNone, kSpecSourceCount - 1);
    if (m_pinnedSpecSrc == specSrc) return;
    m_pinnedSpecSrc = specSrc;
    QSettings("betterbanana", "betterbanana").setValue("flow/specSource", m_pinnedSpecSrc);
    std::fill(std::begin(m_smoothBins), std::end(m_smoothBins), -90.0f);

    QString label = QStringLiteral("Auto (Follow Active)");
    if (m_pinnedSpecSrc >= 0 && m_pinnedSpecSrc < kBuses) {
        label = labelFor(m_shm, false, m_pinnedSpecSrc, QString::fromUtf8(kFlowBusNames[m_pinnedSpecSrc]));
    } else if (m_pinnedSpecSrc >= kBuses && m_pinnedSpecSrc < kSpecSourceCount) {
        const int i = m_pinnedSpecSrc - kBuses;
        label = labelFor(m_shm, true, i, QString::fromUtf8(kFlowStripMeta[i].defaultTitle));
    }
    emit statusMessage(QString("Live Spectrum \u2192 %1").arg(label), 2200);
    update();
}

void FlowStageWidget::stepPinnedSpecSource(int delta)
{
    QVector<int> order;
    order.reserve(1 + kSpecSourceCount);
    order.push_back(kSpecNone);
    for (int i = 0; i < kStrips; ++i) order.push_back(spec_strip_src(i));
    for (int b = 0; b < kBuses; ++b)  order.push_back(spec_bus_src(b));

    int idx = order.indexOf(m_pinnedSpecSrc);
    if (idx < 0) idx = 0;
    const int n = order.size();
    setPinnedSpecSource(order[((idx + delta) % n + n) % n]);
}

void FlowStageWidget::openSpectrumSourceMenu(const QPoint& globalPos)
{
    QMenu m(this);
    QAction* autoAct = m.addAction("Auto (Follow Active)", [this] { setPinnedSpecSource(kSpecNone); });
    autoAct->setCheckable(true);
    autoAct->setChecked(m_pinnedSpecSrc == kSpecNone);

    m.addSection("Inputs");
    for (int i = 0; i < kStrips; ++i) {
        const QString name = labelFor(m_shm, true, i, QString::fromUtf8(kFlowStripMeta[i].defaultTitle));
        const int target = spec_strip_src(i);
        QAction* a = m.addAction(name, [this, target] { setPinnedSpecSource(target); });
        a->setCheckable(true);
        a->setChecked(m_pinnedSpecSrc == target);
    }

    m.addSection("Outputs");
    for (int b = 0; b < kBuses; ++b) {
        const QString name = labelFor(m_shm, false, b, QString::fromUtf8(kFlowBusNames[b]));
        const int target = spec_bus_src(b);
        QAction* a = m.addAction(name, [this, target] { setPinnedSpecSource(target); });
        a->setCheckable(true);
        a->setChecked(m_pinnedSpecSrc == target);
    }
    m.exec(globalPos);
}

QString FlowStageWidget::activeVocalPreset() const
{
    return m_center ? m_center->activePreset() : QStringLiteral("Studio Singing");
}

QString FlowStageWidget::activeVocalKey() const
{
    return m_center ? m_center->shortScale() : QStringLiteral("C Min");
}

void FlowStageWidget::selectStrip(int idx)
{
    idx = std::clamp(idx, 0, kStrips - 1);
    if (m_selectedStrip != idx) {
        m_selectedStrip = idx;
        for (int i = 0; i < m_sources.size(); ++i)
            m_sources[i]->setSelected(i == idx);
        syncFromShm();
        update();
    }
}

void FlowStageWidget::setHoveredStrip(int idx)
{
    if (m_hoveredStrip != idx) {
        m_hoveredStrip = idx;
        syncFromShm();
        update();
    }
}

void FlowStageWidget::setHoveredBus(int bus)
{
    if (m_hoveredBus != bus) {
        m_hoveredBus = bus;
        update();
    }
}

void FlowStageWidget::toggleRouteForSelected(int bus)
{
    if (bus < 0 || bus >= kBuses) return;
    const int strip = focusStripIndex();
    const bool cur = m_shm->strip[strip].bus_on[bus].load(std::memory_order_relaxed) != 0;
    m_shm->strip[strip].bus_on[bus].store(cur ? 0 : 1, std::memory_order_relaxed);
    syncFromShm();
    update();
}

void FlowStageWidget::beginCableDrag(int strip, const QPointF& globalPos)
{
    m_dragSrcStrip = std::clamp(strip, 0, kStrips - 1);
    selectStrip(m_dragSrcStrip);
    moveCableDrag(globalPos);
}

void FlowStageWidget::moveCableDrag(const QPointF& globalPos)
{
    if (m_dragSrcStrip < 0) return;
    m_dragCursorPos = QPointF(mapFromGlobal(globalPos.toPoint()));
    m_dragHoverBus = -1;
    for (int b = 0; b < m_dests.size(); ++b) {
        const QRect r(m_dests[b]->mapTo(this, QPoint(0, 0)), m_dests[b]->size());
        if (r.adjusted(-18, -6, 6, 6).contains(m_dragCursorPos.toPoint())) {
            m_dragHoverBus = b;
            break;
        }
    }
    update();
}

void FlowStageWidget::endCableDrag(const QPointF& globalPos)
{
    moveCableDrag(globalPos);
    const int src = m_dragSrcStrip;
    const int bus = m_dragHoverBus;
    m_dragSrcStrip = -1;
    m_dragHoverBus = -1;
    if (src >= 0 && bus >= 0 && bus < kBuses) {
        const bool cur = m_shm->strip[src].bus_on[bus].load(std::memory_order_relaxed) != 0;
        m_shm->strip[src].bus_on[bus].store(cur ? 0 : 1, std::memory_order_relaxed);
        const QString sName = labelFor(m_shm, true, src, QString::fromUtf8(kFlowStripMeta[src].defaultTitle));
        const QString bName = labelFor(m_shm, false, bus, QString::fromUtf8(kFlowBusNames[bus]));
        emit statusMessage(cur ? QString("Unrouted %1 \u2715 %2").arg(sName, bName)
                               : QString("Routed %1 \u2192 %2").arg(sName, bName), 2800);
        syncFromShm();
    }
    update();
}

void FlowStageWidget::setDeviceChoices(const QVector<QPair<QString, QString>>& sources,
                                       const QVector<QPair<QString, QString>>& sinks,
                                       const QString hwIn[kHwStrips],
                                       const QString busOut[kPhysBuses])
{
    m_srcChoices = sources;
    m_sinkChoices = sinks;
    setCurrentDevices(hwIn, busOut);
}

void FlowStageWidget::setCurrentDevices(const QString hwIn[kHwStrips],
                                        const QString busOut[kPhysBuses])
{
    for (int i = 0; i < kHwStrips; ++i) {
        m_hwIn[i] = hwIn[i];
        m_sources[i]->setDeviceList(m_srcChoices, m_hwIn[i]);
    }
    for (int b = 0; b < kPhysBuses; ++b) {
        m_busOut[b] = busOut[b];
        m_dests[b]->setSinks(m_sinkChoices, m_busOut[b]);
    }
}

void FlowStageWidget::setVocalState(bool running, bool busy)
{
    m_vocalRunning = running;
    m_vocalBusy = busy;
    if (m_center) m_center->setServiceState(running, busy);
    update();
}

void FlowStageWidget::refreshVocalState()
{
    if (m_center) m_center->refreshFromDaemon();
}

void FlowStageWidget::syncFromShm()
{
    const int focus = focusStripIndex();
    const QColor selCol = flowStripPalette(focus).core;
    for (int b = 0; b < kBuses; ++b) {
        const bool routed = m_shm->strip[focus].bus_on[b].load(std::memory_order_relaxed) != 0;
        m_dests[b]->setSelectedStripRouted(routed, selCol);
    }
    for (auto* s : m_sources) s->update();
    for (auto* d : m_dests) d->update();
    update();
}

void FlowStageWidget::tick(bool engineLive)
{
    m_engineLive = engineLive;
    const double rawDt = m_frameClock.isValid() ? (m_frameClock.restart() / 1000.0) : (1.0 / 60.0);
    const double dt = std::clamp(rawDt, 0.004, 0.05);
    m_wavePhase += dt * 3.1;
    if (m_wavePhase > 10000.0) m_wavePhase -= 10000.0;

    const float atk  = float(1.0 - std::exp(-dt * 28.0));
    const float rel  = float(1.0 - std::exp(-dt * 9.0));
    const float pRel = float(dt * 0.28);

    float rawStripPre[kStrips] = {};
    for (int i = 0; i < kStrips; ++i) {
        float lv = 0.0f;
        if (engineLive) {
            const float post = std::max(
                m_shm->meters.strip_post[i][0].load(std::memory_order_relaxed),
                m_shm->meters.strip_post[i][1].load(std::memory_order_relaxed));
            const float pre = std::max(
                m_shm->meters.strip_pre[i][0].load(std::memory_order_relaxed),
                m_shm->meters.strip_pre[i][1].load(std::memory_order_relaxed));
            rawStripPre[i] = pre;
            const bool muted = m_shm->strip[i].mute.load(std::memory_order_relaxed) != 0;
            lv = linToPerceptual(muted ? pre * 0.35f : std::max(post, pre * 0.72f));
        }
        const float k = lv > m_smoothStripLv[i] ? atk : rel;
        m_smoothStripLv[i] += (lv - m_smoothStripLv[i]) * k;
        m_peakStripLv[i] = std::max(m_smoothStripLv[i], std::max(0.0f, m_peakStripLv[i] - pRel));
        m_sources[i]->setWavePhase(m_wavePhase);
        m_sources[i]->setMeterLevel(m_smoothStripLv[i], m_peakStripLv[i]);
        m_sources[i]->update();
    }

    float rawBusOut[kBuses] = {};
    for (int b = 0; b < kBuses; ++b) {
        float lv = 0.0f;
        if (engineLive) {
            const float bo = std::max(
                m_shm->meters.bus_out[b][0].load(std::memory_order_relaxed),
                m_shm->meters.bus_out[b][1].load(std::memory_order_relaxed));
            rawBusOut[b] = bo;
            lv = linToPerceptual(bo);
        }
        const float k = lv > m_smoothBusLv[b] ? atk : rel;
        m_smoothBusLv[b] += (lv - m_smoothBusLv[b]) * k;
        m_peakBusLv[b] = std::max(m_smoothBusLv[b], std::max(0.0f, m_peakBusLv[b] - pRel));
        m_dests[b]->setWavePhase(m_wavePhase);
        m_dests[b]->setMeterLevel(m_smoothBusLv[b], m_peakBusLv[b]);
        m_dests[b]->update();
    }

    // Live 64-bin FFT spectrum monitoring (yields automatically whenever any modal dialog opens)
    const int focus = focusStripIndex();
    int wantSpec = kSpecNone;
    QString monLabel;
    QColor monCol("#b78eff");
    float monLv = 0.0f;
    double shmInDb = double(linToDb(rawStripPre[focus]));
    const bool isPinned = (m_pinnedSpecSrc != kSpecNone);

    if (engineLive && isVisible() && QApplication::activeModalWidget() == nullptr) {
        if (isPinned) {
            wantSpec = m_pinnedSpecSrc;
            if (m_pinnedSpecSrc < kBuses) {
                const int b = m_pinnedSpecSrc;
                monLabel = labelFor(m_shm, false, b, QString::fromUtf8(kFlowBusNames[b]));
                monCol = flowBusAccent(b);
                monLv = m_smoothBusLv[b];
                shmInDb = double(linToDb(rawBusOut[b]));
            } else {
                const int i = std::clamp(m_pinnedSpecSrc - kBuses, 0, kStrips - 1);
                monLabel = labelFor(m_shm, true, i, QString::fromUtf8(kFlowStripMeta[i].defaultTitle));
                monCol = flowStripPalette(i).core;
                monLv = m_smoothStripLv[i];
                shmInDb = double(linToDb(rawStripPre[i]));
            }
        } else if (m_hoveredBus >= 0) {
            wantSpec = spec_bus_src(m_hoveredBus);
            monLabel = labelFor(m_shm, false, m_hoveredBus, QString::fromUtf8(kFlowBusNames[m_hoveredBus]));
            monCol = flowBusAccent(m_hoveredBus);
            monLv = m_smoothBusLv[m_hoveredBus];
        } else if (m_vocalRunning && (focus == 0 || focus == 2)) {
            wantSpec = spec_strip_src(2);
            monLabel = QStringLiteral("Vocal Chain");
            monCol = flowStripPalette(2).core;
            monLv = m_smoothStripLv[2];
        } else if (m_smoothStripLv[focus] > 0.02f) {
            wantSpec = spec_strip_src(focus);
            monLabel = labelFor(m_shm, true, focus, QString::fromUtf8(kFlowStripMeta[focus].defaultTitle));
            monCol = flowStripPalette(focus).core;
            monLv = m_smoothStripLv[focus];
        } else {
            // Auto-follow loudest active bus/source so spectrum reflects whatever audio is playing
            int bestBus = 0;
            for (int b = 1; b < kBuses; ++b)
                if (m_smoothBusLv[b] > m_smoothBusLv[bestBus]) bestBus = b;
            wantSpec = spec_bus_src(bestBus);
            monLabel = labelFor(m_shm, false, bestBus, QString::fromUtf8(kFlowBusNames[bestBus]));
            monCol = flowBusAccent(bestBus);
            monLv = m_smoothBusLv[bestBus];
        }
        if (wantSpec != m_ownedSpecSrc) {
            m_shm->spec.source.store(wantSpec, std::memory_order_relaxed);
            m_ownedSpecSrc = wantSpec;
            std::fill(std::begin(m_smoothBins), std::end(m_smoothBins), -90.0f);
        }
    }

    const bool specValid = engineLive && m_shm->spec.seq.load(std::memory_order_relaxed) > 0;
    const float specAtk = float(1.0 - std::exp(-dt * 26.0));
    const float specRel = float(1.0 - std::exp(-dt * 11.0));
    for (int k = 0; k < kSpecBins; ++k) {
        const float target = specValid ? m_shm->spec.bin_db[k].load(std::memory_order_relaxed) : -90.0f;
        const float sk = target > m_smoothBins[k] ? specAtk : specRel;
        m_smoothBins[k] += (target - m_smoothBins[k]) * sk;
    }

    if (m_center) {
        m_center->setShmAudio(m_smoothBins, monLabel, monCol, isPinned, monLv,
                              shmInDb, double(linToDb(rawBusOut[0])));
        m_center->tickFrame(dt, m_wavePhase);
    }
    update();
}

void FlowStageWidget::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const Theme& t = theme();
    const QColor vocCol = flowStripPalette(2).core;
    const QColor micCol = flowStripPalette(0).core;
    const QColor bus0Col = flowBusAccent(0);

    // Rich themed backdrop behind translucent liquid glass cards
    QLinearGradient bg(0, 0, 0, height());
    bg.setColorAt(0.0,  bbcolor::nudge(t.bg, t.dark ? 2.5 : 1.5));
    bg.setColorAt(0.55, t.bg);
    bg.setColorAt(1.0,  bbcolor::nudge(t.bg, t.dark ? -2.0 : -2.5));
    p.fillRect(rect(), bg);

    // Soft atmospheric nebula washes visible softly through the translucent glass cards
    auto drawNebula = [&](QPointF center, qreal rad, QColor c) {
        QRadialGradient rg(center, rad);
        rg.setColorAt(0.0, c);
        rg.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(rect(), rg);
    };
    const int nA = t.dark ? 30 : 22;
    drawNebula(QPointF(width() * 0.14, height() * 0.88), width() * 0.35, withAlpha(micCol, nA));
    drawNebula(QPointF(width() * 0.50, height() * 0.52), width() * 0.42, withAlpha(vocCol, nA - 2));
    drawNebula(QPointF(width() * 0.86, height() * 0.78), width() * 0.36, withAlpha(bus0Col, nA - 6));

    if (!m_center || m_sources.size() != kStrips || m_dests.size() != kBuses) return;

    auto portPos = [this](QWidget* w, const QPoint& localPt) -> QPointF {
        return QPointF(w->mapTo(this, localPt));
    };

    const QRect centerGeom = m_center->geometry();
    const QPointF vocIn  = portPos(m_center, m_center->leftPortLocalPos());
    const QPointF vocOut = portPos(m_center, m_center->rightPortLocalPos());

    auto drawGlowRibbon = [&](const QPainterPath& path, const QColor& cStart, const QColor& cEnd,
                              double opacity, bool activeSignal) {
        QLinearGradient grad(path.pointAtPercent(0.0), path.pointAtPercent(1.0));
        grad.setColorAt(0.0, cStart);
        grad.setColorAt(1.0, cEnd);

        p.save();
        // 1. Wide outer bloom
        p.setOpacity(opacity * (activeSignal ? 0.30 : 0.16));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QBrush(grad), 9.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);

        // 2. Medium aura
        p.setOpacity(opacity * (activeSignal ? 0.58 : 0.34));
        p.setPen(QPen(QBrush(grad), 4.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);

        // 3. Crisp bright core wire
        p.setOpacity(opacity * 0.95);
        p.setPen(QPen(QBrush(grad), 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);

        // Animated luminous signal pulse bead when live audio or selected strip is flowing
        if (activeSignal && opacity > 0.7) {
            const double t = std::fmod(m_wavePhase * 0.14, 1.0);
            const QPointF dot = path.pointAtPercent(t);
            QRadialGradient pg(dot, 7.0);
            pg.setColorAt(0.0, QColor(255, 255, 255, 220));
            pg.setColorAt(1.0, QColor(cEnd.red(), cEnd.green(), cEnd.blue(), 0));
            p.setOpacity(0.95);
            p.setPen(Qt::NoPen);
            p.setBrush(pg);
            p.drawEllipse(dot, 7.0, 7.0);
        }
        p.restore();
    };

    const qreal leftGapX  = centerGeom.left() - 22.0;
    const qreal rightGapX = centerGeom.right() + 22.0;
    const qreal gutterBaseY = centerGeom.bottom() + 10.0;

    auto drawBottomRail = [&](const QPointF& src, const QPointF& dst,
                              const QColor& cStart, const QColor& cEnd,
                              int laneRank, double opacity, bool activeSignal) {
        const qreal laneY = std::min<qreal>(height() - 6.0, gutterBaseY + laneRank * 6.5);
        QPainterPath rail;
        rail.moveTo(src);
        rail.cubicTo(QPointF(src.x() + 34.0, src.y()),
                     QPointF(leftGapX - 28.0, laneY),
                     QPointF(leftGapX, laneY));
        rail.lineTo(QPointF(rightGapX, laneY));
        rail.cubicTo(QPointF(rightGapX + 28.0, laneY),
                     QPointF(dst.x() - 34.0, dst.y()),
                     dst);
        drawGlowRibbon(rail, cStart, cEnd, opacity, activeSignal);
    };

    // Subtle ambient connection if Vocal Chain runs while viewing another channel
    if (m_vocalRunning && m_hoveredBus < 0 && focusStripIndex() != 0 && focusStripIndex() != 2) {
        const QPointF pMic = portPos(m_sources[0], m_sources[0]->portDotLocalPos());
        QPainterPath faintVoc;
        faintVoc.moveTo(pMic);
        const qreal midX = (pMic.x() + vocIn.x()) * 0.5;
        faintVoc.cubicTo(QPointF(midX, pMic.y()), QPointF(midX, vocIn.y()), vocIn);
        drawGlowRibbon(faintVoc, micCol, vocCol, 0.22, false);
    }

    // 1. Live drag-to-patch cable preview
    if (m_dragSrcStrip >= 0 && m_dragSrcStrip < m_sources.size()) {
        const QPointF src = portPos(m_sources[m_dragSrcStrip], m_sources[m_dragSrcStrip]->portDotLocalPos());
        const QPointF dst = (m_dragHoverBus >= 0 && m_dragHoverBus < m_dests.size())
            ? portPos(m_dests[m_dragHoverBus], m_dests[m_dragHoverBus]->portDotLocalPos())
            : m_dragCursorPos;
        const QColor endCol = (m_dragHoverBus >= 0) ? flowBusAccent(m_dragHoverBus) : t.text;
        QPainterPath dragPath;
        dragPath.moveTo(src);
        const qreal span = std::max(60.0, std::fabs(dst.x() - src.x()) * 0.42);
        dragPath.cubicTo(QPointF(src.x() + span, src.y()),
                         QPointF(dst.x() - span, dst.y()),
                         dst);
        drawGlowRibbon(dragPath, flowStripPalette(m_dragSrcStrip).core, endCol, 1.0, true);
        return;
    }

    // 2. Hovering a Destination card: show ONLY active sources entering that destination
    if (m_hoveredBus >= 0 && m_hoveredBus < kBuses) {
        const QPointF dst = portPos(m_dests[m_hoveredBus], m_dests[m_hoveredBus]->portDotLocalPos());
        const QColor dstCol = flowBusAccent(m_hoveredBus);
        int lane = 0;
        for (int i = 0; i < kStrips; ++i) {
            if (m_shm->strip[i].bus_on[m_hoveredBus].load(std::memory_order_relaxed) == 0) continue;
            if (i == 2 && m_vocalRunning) {
                const QPointF pMic = portPos(m_sources[0], m_sources[0]->portDotLocalPos());
                QPainterPath toVoc;
                toVoc.moveTo(pMic);
                const qreal midX = (pMic.x() + vocIn.x()) * 0.5;
                toVoc.cubicTo(QPointF(midX, pMic.y()), QPointF(midX, vocIn.y()), vocIn);
                drawGlowRibbon(toVoc, micCol, vocCol, 0.92, true);

                QPainterPath outPath;
                outPath.moveTo(vocOut);
                const qreal mx = (vocOut.x() + dst.x()) * 0.5;
                outPath.cubicTo(QPointF(mx, vocOut.y()), QPointF(mx, dst.y()), dst);
                drawGlowRibbon(outPath, vocCol, dstCol, 0.98, true);
                continue;
            }
            const QPointF src = portPos(m_sources[i], m_sources[i]->portDotLocalPos());
            drawBottomRail(src, dst, flowStripPalette(i).core, dstCol,
                           lane++, 0.92, m_smoothStripLv[i] > 0.03f || true);
        }
        return;
    }

    // 3. Default / Hovered Source focus: show ONLY focusStrip's dedicated non-overlapping cables
    const int focus = focusStripIndex();
    if (m_vocalRunning && (focus == 0 || focus == 2)) {
        const QPointF pMic = portPos(m_sources[0], m_sources[0]->portDotLocalPos());
        QPainterPath toVoc;
        toVoc.moveTo(pMic);
        const qreal midX = (pMic.x() + vocIn.x()) * 0.5;
        toVoc.cubicTo(QPointF(midX, pMic.y()), QPointF(midX, vocIn.y()), vocIn);
        drawGlowRibbon(toVoc, micCol, vocCol, 0.96, true);

        for (int b = 0; b < kBuses; ++b) {
            if (m_shm->strip[2].bus_on[b].load(std::memory_order_relaxed) == 0) continue;
            const QPointF dst = portPos(m_dests[b], m_dests[b]->portDotLocalPos());
            QPainterPath outPath;
            outPath.moveTo(vocOut);
            const qreal mx = (vocOut.x() + dst.x()) * 0.5;
            outPath.cubicTo(QPointF(mx, vocOut.y()), QPointF(mx, dst.y()), dst);
            drawGlowRibbon(outPath, vocCol, flowBusAccent(b), 0.96, true);
        }
        if (focus == 0 && m_shm->strip[0].mute.load(std::memory_order_relaxed) == 0) {
            int lane = 0;
            const QPointF src = portPos(m_sources[0], m_sources[0]->portDotLocalPos());
            for (int b = 0; b < kBuses; ++b) {
                if (m_shm->strip[0].bus_on[b].load(std::memory_order_relaxed) == 0) continue;
                const QPointF dst = portPos(m_dests[b], m_dests[b]->portDotLocalPos());
                drawBottomRail(src, dst, micCol, flowBusAccent(b),
                               lane++, 0.85, m_smoothStripLv[0] > 0.03f);
            }
        }
        return;
    }

    const QPointF src = portPos(m_sources[focus], m_sources[focus]->portDotLocalPos());
    int lane = 0;
    for (int b = 0; b < kBuses; ++b) {
        if (m_shm->strip[focus].bus_on[b].load(std::memory_order_relaxed) == 0) continue;
        const QPointF dst = portPos(m_dests[b], m_dests[b]->portDotLocalPos());
        drawBottomRail(src, dst, flowStripPalette(focus).core, flowBusAccent(b),
                       lane++, 0.96, true);
    }
}
