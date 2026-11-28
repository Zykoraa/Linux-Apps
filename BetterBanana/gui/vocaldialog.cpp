#include "vocaldialog.h"
#include "knob.h"
#include "metrics.h"

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalSocket>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <memory>

namespace {

struct VocalPresetDef {
    const char* name;
    const char* desc;
    double warmth, clarity, comp, deess, reverb, room, slap, tune, speed;
    int scale;
};

constexpr VocalPresetDef kPresets[] = {
    { "Studio Lead",
      "Balanced modern singing \u2014 crisp presence, smooth glue, medium plate.",
      45, 55, 55, 50, 38, 45, 35, 0, 45, 0 },
    { "Close & Warm",
      "Intimate booth tone \u2014 rich low-mid body, cozy tube warmth, tight dark room.",
      82, 25, 42, 45, 16, 15, 8, 0, 55, 0 },
    { "Lush Ballad",
      "Wide, airy, emotional \u2014 silky highs and big spacious stereo plate.",
      55, 65, 50, 55, 62, 80, 40, 0, 55, 0 },
    { "Crisp Pop",
      "Upfront radio vocal \u2014 tight lows, punchy compression, bright sheen.",
      30, 80, 75, 65, 32, 35, 45, 0, 30, 0 },
    { "Clean Dry",
      "Zero reverb or delay \u2014 pure studio EQ, dynamics, and gentle warmth.",
      50, 50, 45, 45, 0, 20, 0, 0, 45, 0 },
    { "Tuned Pop",
      "Modern pitch-corrected pop \u2014 crisp tone with active Auto-Tune (pick song key).",
      32, 75, 70, 60, 36, 40, 40, 85, 20, 0 },
    { "Broadcast / Talk",
      "Radio / podcast speaking voice \u2014 warm chest, crisp clarity, firm leveling, zero reverb.",
      66, 68, 72, 60, 0, 15, 0, 0, 45, 0 },
};

const char* kScales[] = {
    "Chromatic",
    "C Major",  "Db Major", "D Major",  "Eb Major", "E Major",  "F Major",
    "F# Major", "G Major",  "Ab Major", "A Major",  "Bb Major", "B Major",
    "C Minor",  "Db Minor", "D Minor",  "Eb Minor", "E Minor",  "F Minor",
    "F# Minor", "G Minor",  "Ab Minor", "A Minor",  "Bb Minor", "B Minor",
};

QString configStatePath()
{
    QString cfg = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (cfg.isEmpty()) cfg = QDir::homePath() + "/.config";
    return cfg + "/betterbanana/vocal-state.json";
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

QJsonObject presetValuesObj(const VocalPresetDef& p)
{
    QJsonObject v;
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

const VocalPresetDef* findPreset(const QString& name)
{
    for (const auto& p : kPresets)
        if (name.compare(QLatin1String(p.name), Qt::CaseInsensitive) == 0)
            return &p;
    return nullptr;
}

QString matchPresetName(const QJsonObject& vals)
{
    auto close = [](double a, double b) { return std::fabs(a - b) < 0.5; };
    for (const auto& p : kPresets) {
        if (close(vals.value("warmth").toDouble(), p.warmth)
            && close(vals.value("clarity").toDouble(), p.clarity)
            && close(vals.value("compression").toDouble(), p.comp)
            && close(vals.value("deesser").toDouble(), p.deess)
            && close(vals.value("reverb").toDouble(), p.reverb)
            && close(vals.value("room_size").toDouble(), p.room)
            && close(vals.value("slapback").toDouble(), p.slap)
            && close(vals.value("autotune").toDouble(), p.tune)
            && close(vals.value("tune_speed").toDouble(), p.speed)
            && vals.value("scale").toInt() == p.scale) {
            return QString::fromUtf8(p.name);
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
    while (!buf.contains('\n') && buf.size() < 16384) {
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
    int timeoutMs = 400)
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
        if (nl < 0 && buf->size() < 16384) return;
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
    def["preset"] = QString::fromUtf8(kPresets[0].name);
    def["values"] = presetValuesObj(kPresets[0]);
    return def;
}

bool writeOfflineState(const QJsonObject& state, QString* err = nullptr)
{
    const QString path = configStatePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (err) *err = f.errorString();
        return false;
    }
    f.write(QJsonDocument(state).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (err) *err = f.errorString();
        return false;
    }
    return true;
}

QLabel* makeCap(const QString& text)
{
    auto* l = new QLabel(text);
    l->setProperty("role", "caption");
    l->setAlignment(Qt::AlignHCenter);
    return l;
}

} // namespace

QStringList VocalDialog::presetNames()
{
    QStringList names;
    for (const auto& p : kPresets) names << QString::fromUtf8(p.name);
    return names;
}

QString VocalDialog::readSavedPresetName()
{
    QJsonObject resp;
    if (sendSocketRequest(QJsonObject{{"cmd", "get"}}, &resp, nullptr)) {
        const QString p = resp.value("state").toObject().value("preset").toString();
        if (!p.isEmpty()) return p;
    }
    return readOfflineState().value("preset").toString(QString::fromUtf8(kPresets[0].name));
}

void VocalDialog::readSavedPresetNameAsync(QObject* ctx, std::function<void(const QString&)> done)
{
    sendSocketRequestAsync(QJsonObject{{"cmd", "get"}}, ctx,
                           [cb = std::move(done)](bool ok, const QJsonObject& resp, const QString&) {
        QString name;
        if (ok) name = resp.value("state").toObject().value("preset").toString();
        if (name.isEmpty())
            name = readOfflineState().value("preset").toString(QString::fromUtf8(kPresets[0].name));
        if (cb) cb(name);
    });
}

bool VocalDialog::sendPreset(const QString& name, QString* err)
{
    const VocalPresetDef* p = findPreset(name);
    if (!p) {
        if (err) *err = QStringLiteral("Unknown preset");
        return false;
    }
    QJsonObject resp;
    QString sockErr;
    if (sendSocketRequest(QJsonObject{{"cmd", "preset"}, {"name", QString::fromUtf8(p->name)}},
                          &resp, &sockErr)) {
        return true;
    }
    QJsonObject st;
    st["preset"] = QString::fromUtf8(p->name);
    st["values"] = presetValuesObj(*p);
    return writeOfflineState(st, err);
}

void VocalDialog::sendPresetAsync(const QString& name, QObject* ctx,
                                  std::function<void(bool, const QString&)> done)
{
    const VocalPresetDef* p = findPreset(name);
    if (!p) {
        if (done) done(false, QStringLiteral("Unknown preset"));
        return;
    }
    const VocalPresetDef def = *p;
    sendSocketRequestAsync(QJsonObject{{"cmd", "preset"}, {"name", QString::fromUtf8(def.name)}},
                           ctx,
                           [def, cb = std::move(done)](bool ok, const QJsonObject&, const QString&) {
        if (ok) {
            if (cb) cb(true, QString());
            return;
        }
        QJsonObject st;
        st["preset"] = QString::fromUtf8(def.name);
        st["values"] = presetValuesObj(def);
        QString writeErr;
        const bool wrote = writeOfflineState(st, &writeErr);
        if (cb) cb(wrote, writeErr);
    });
}

Knob* VocalDialog::addKnob(QGridLayout* g, int row, int col, const QString& cap,
                           int lo, int hi, int def, const QString& tip)
{
    auto* k = new Knob(lo, hi, def, false, "%");
    k->setScale(1.0);
    k->setDecimals(0);
    k->setFixedSize(bbui::px(50), bbui::px(58));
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
    : QDialog(parent), m_status(this)
{
    setWindowTitle("Vocal Chain - Tune");

    auto* root = new QVBoxLayout(this);
    bbdlg::chrome(root);
    root->addWidget(bbdlg::header(
        "Vocal Chain",
        "Simple studio controls for the LV2 rack on Cable 2. Presets and knobs "
        "update live with zero audio dropouts."));

    // --- Preset bar ---
    auto* pbar = new QHBoxLayout;
    pbar->setSpacing(bbui::gapM());
    pbar->addWidget(makeCap("PRESET"));
    m_preset = new QComboBox;
    m_preset->setMinimumWidth(bbui::px(180));
    for (const auto& p : kPresets) m_preset->addItem(QString::fromUtf8(p.name), QString::fromUtf8(p.name));
    m_preset->insertSeparator(m_preset->count());
    m_preset->addItem("(Custom)", QStringLiteral("Custom"));
    connect(m_preset, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating) return;
        const QString name = m_preset->currentData().toString();
        if (name == QLatin1String("Custom")) return;
        applyPreset(name);
    });
    pbar->addWidget(m_preset);

    m_desc = new QLabel;
    m_desc->setProperty("role", "prose");
    m_desc->setWordWrap(true);
    pbar->addWidget(m_desc, 1);
    root->addLayout(pbar);

    // --- Group 1: Tone & Dynamics ---
    auto* toneBox = new QGroupBox("TONE & DYNAMICS");
    auto* toneGrid = new QGridLayout(toneBox);
    toneGrid->setHorizontalSpacing(bbui::gapL());
    toneGrid->setVerticalSpacing(bbui::gapS());
    m_warmth = addKnob(toneGrid, 0, 0, "WARMTH", 0, 100, 45,
                       "Rich low-mid chest body + warm tube saturation.");
    m_clarity = addKnob(toneGrid, 0, 1, "CLARITY", 0, 100, 55,
                        "Vocal presence and airy top-end brightness.");
    m_comp = addKnob(toneGrid, 0, 2, "COMP", 0, 100, 55,
                     "Smooths loud and quiet singing so your voice stays upfront.");
    m_deess = addKnob(toneGrid, 0, 3, "DE-ESS", 0, 100, 50,
                      "Tames sharp 's' and 'sh' sibilance.");
    root->addWidget(toneBox);

    // --- Group 2: Space & Depth + Group 3: Pitch Correction ---
    auto* midRow = new QHBoxLayout;
    midRow->setSpacing(bbui::gapM());

    auto* spaceBox = new QGroupBox("SPACE & DEPTH");
    auto* spaceGrid = new QGridLayout(spaceBox);
    spaceGrid->setHorizontalSpacing(bbui::gapL());
    spaceGrid->setVerticalSpacing(bbui::gapS());
    m_reverb = addKnob(spaceGrid, 0, 0, "REVERB", 0, 100, 38,
                       "Studio plate reverb amount (0% = completely dry).");
    m_room = addKnob(spaceGrid, 0, 1, "ROOM", 0, 100, 45,
                     "Tight cozy booth (low) to big spacious hall (high).");
    m_slap = addKnob(spaceGrid, 0, 2, "SLAPBACK", 0, 100, 35,
                     "Subtle short vocal echo for thickness.");
    midRow->addWidget(spaceBox, 3);

    auto* tuneBox = new QGroupBox("PITCH CORRECTION");
    auto* tuneGrid = new QGridLayout(tuneBox);
    tuneGrid->setHorizontalSpacing(bbui::gapL());
    tuneGrid->setVerticalSpacing(bbui::gapS());
    m_tune = addKnob(tuneGrid, 0, 0, "TUNE", 0, 100, 0,
                     "Auto-Tune strength (0% = natural singing, 85-100% = locked).");
    m_speed = addKnob(tuneGrid, 0, 1, "SPEED", 0, 100, 45,
                      "0% = fast hard-tune snap, 50%+ = smooth natural correction.");
    auto* scaleCol = new QVBoxLayout;
    scaleCol->setSpacing(bbui::gapXS());
    scaleCol->addWidget(makeCap("KEY / SCALE"));
    m_scale = new QComboBox;
    for (int i = 0; i < (int)(sizeof(kScales) / sizeof(kScales[0])); ++i)
        m_scale->addItem(QString::fromUtf8(kScales[i]), i);
    m_scale->setToolTip("Pick the song key for cleaner pitch correction (or Chromatic for any note).");
    connect(m_scale, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating) return;
        pushValues();
    });
    scaleCol->addWidget(m_scale);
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
        applyPreset(findPreset(cur) ? cur : QString::fromUtf8(kPresets[0].name));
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

    m_pushTimer = new QTimer(this);
    m_pushTimer->setSingleShot(true);
    connect(m_pushTimer, &QTimer::timeout, this, &VocalDialog::pushValues);

    loadCurrentState();
    bbdlg::tameDefaults(this, closeBtn);
    bbdlg::rememberGeometry(this, "vocalDialog");
}

void VocalDialog::updateDesc(const QString& preset)
{
    if (const VocalPresetDef* p = findPreset(preset)) {
        m_desc->setText(QString::fromUtf8(p->desc));
    } else {
        m_desc->setText("Custom tweaks \u2014 live on Cable 2.");
    }
}

void VocalDialog::applyStateToUi(const QString& preset, const QJsonObject& vals)
{
    m_updating = true;
    auto setK = [](Knob* k, double v) {
        if (k && !k->isDragging()) k->setValue(int(std::lround(v)));
    };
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
    {
        QSignalBlocker b(m_preset);
        int idx = m_preset->findData(preset);
        if (idx < 0) idx = m_preset->findData("Custom");
        m_preset->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    updateDesc(preset);
    m_updating = false;
}

QJsonObject VocalDialog::collectValues() const
{
    QJsonObject vals;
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
    applyStateToUi(offline.value("preset").toString("Studio Lead"), offline.value("values").toObject());

    sendSocketRequestAsync(QJsonObject{{"cmd", "get"}}, this,
                           [this](bool ok, const QJsonObject& resp, const QString&) {
        if (ok) {
            const QJsonObject st = resp.value("state").toObject();
            applyStateToUi(st.value("preset").toString("Studio Lead"), st.value("values").toObject());
            m_status.say("Connected live to vocal daemon", 2500);
        } else {
            m_status.say("Vocal Chain is off \u2014 changes saved for next start", 3500);
        }
    });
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
    const VocalPresetDef* p = findPreset(name);
    if (!p) return;
    const QString pName = QString::fromUtf8(p->name);
    applyStateToUi(pName, presetValuesObj(*p));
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
    const VocalPresetDef* p = findPreset(name);
    if (!p) return;
    const VocalPresetDef def = *p;
    m_reqInFlight = true;
    sendSocketRequestAsync(QJsonObject{{"cmd", "preset"}, {"name", QString::fromUtf8(def.name)}},
                           this,
                           [this, def](bool ok, const QJsonObject& resp, const QString&) {
        m_reqInFlight = false;
        if (ok) {
            if (!m_hasPendingPush && m_pendingPreset.isEmpty()) {
                const QJsonObject st = resp.value("state").toObject();
                applyStateToUi(st.value("preset").toString(), st.value("values").toObject());
                m_status.say(QString("Applied \"%1\" live").arg(def.name));
                emit presetChanged(QString::fromUtf8(def.name));
            }
        } else {
            QJsonObject st;
            st["preset"] = QString::fromUtf8(def.name);
            st["values"] = presetValuesObj(def);
            writeOfflineState(st);
            if (!m_hasPendingPush && m_pendingPreset.isEmpty()) {
                m_status.say(QString("Saved \"%1\" (will apply on Start)").arg(def.name));
                emit presetChanged(QString::fromUtf8(def.name));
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
            pname = matchPresetName(vals);
            QJsonObject st;
            st["preset"] = pname;
            st["values"] = vals;
            writeOfflineState(st);
        }
        if (!m_hasPendingPush && m_pendingPreset.isEmpty()) {
            QSignalBlocker b(m_preset);
            int idx = m_preset->findData(pname);
            if (idx < 0) idx = m_preset->findData("Custom");
            m_preset->setCurrentIndex(idx >= 0 ? idx : 0);
            updateDesc(pname);
            emit presetChanged(pname);
        }
        dispatchNextRequest();
    });
}
