// betterbanana - preset save/load.
//
// A preset is the whole mixer state as plain text: one "key value" per line,
// value being everything after the first space (device names may contain
// almost anything, so no further splitting). Header-only so the engine, the
// GUI and bb-ctl all read and write exactly the same thing.
//
// The text form is the unit of undo as well as the unit of storage, so
// serialize/deserialize are the primitives and the file functions wrap them.
#pragma once

#include "protocol.h"

#include <unistd.h>
#include <sys/stat.h>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <string>

namespace bb {

// 10 added the pre-fader sends (strip.N.send, bus.N.prefader), the bus
// auto-level and the stream guard mode.
// 9 added the strip and bus delays, so an alignment survives a restart.
// 8 added the bus mode, so a bus that drives a surround card comes back as one.
// 7 added pitch correction to the voice changer. 6 added its reverb. 5 added its independent formant control,
// 4 the voice changer itself. 3 added the per-strip parametric EQ,
// and the two strip fields (mono-source fold, limiter ceiling) that had never
// been written. 2 added the per-band filter type / bypass flag and the bus EQ
// preamp. All still load: every field a file omits is reset to its default
// rather than left over from whatever was loaded before.
constexpr int kPresetVersion = 10;

inline float clamp_send(double db)
{
    if (!(db > kSendOffDb)) return kSendOffDb;     // also catches NaN and -Inf
    return db > kSendMaxDb ? kSendMaxDb : (float)db;
}

inline float clamp_range(double v, float lo, float hi, float dflt)
{
    if (std::isnan(v)) return dflt;                // NaN -> default; +/-Inf clamps to [lo, hi]
    return v < lo ? lo : v > hi ? hi : (float)v;
}

inline float clamp_finite(double v, float lo, float hi, float dflt)
{
    if (!std::isfinite(v)) return dflt;
    return v < lo ? lo : v > hi ? hi : (float)v;
}

// The delay line has a fixed ceiling; a preset must not be able to ask for more
// than it can hold, whether by hand-editing or by coming from a future version.
inline float clamp_delay(double ms)
{
    if (!(ms > 0.0)) return 0.0f;                  // also catches NaN and -Inf
    return ms > 500.0 ? 500.0f : (float)ms;
}

inline std::string preset_dir()
{
    const char* xdg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    std::string base = xdg && *xdg ? xdg : (std::string(home ? home : ".") + "/.config");
    return base + "/betterbanana";
}
inline std::string presets_path()  { return preset_dir() + "/presets"; }

// ---------------------------------------------------------------------------
// Standing the watchdog down.
//
// A deliberate engine restart takes the virtual nodes out of the graph for a
// second or two, which is exactly the symptom bb-health exists to repair. Left
// alone it would race: restart the engine a second time, then put its own
// last-known-good snapshot back over the mix that was just restored. While the
// deadline in this file is in the future the watchdog skips its checks.
//
// A deadline rather than a flag, so a writer that dies mid-restart releases the
// watchdog by itself instead of disarming it until the next login.
// ---------------------------------------------------------------------------
inline std::string health_inhibit_path() { return preset_dir() + "/health-inhibit"; }

// Holds the watchdog off for `seconds` from now; 0 or less releases it.
inline bool hold_health_watchdog(int seconds)
{
    const std::string path = health_inhibit_path();
    if (seconds <= 0) { ::remove(path.c_str()); return true; }
    mkdir(preset_dir().c_str(), 0755);
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    fprintf(f, "%lld\n", (long long)time(nullptr) + seconds);
    fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
// The startup preset.
//
// The engine used to save the session on exit and reload it on start. It does
// not any more: presets are explicit, and exactly one of them - named here -
// is loaded when the engine comes up. The marker holds either a bare preset
// name or an absolute path.
// ---------------------------------------------------------------------------
inline std::string startup_marker_path() { return preset_dir() + "/startup"; }

// Where a preset called `name` lives. Anything with a slash is a literal path.
inline std::string preset_path_for(const std::string& name)
{
    if (name.empty()) return std::string();
    if (name.find('/') != std::string::npos) return name;
    return presets_path() + "/" + name + ".bbp";
}

// The name recorded in the marker, or empty if none is set.
inline std::string startup_preset_name()
{
    FILE* f = fopen(startup_marker_path().c_str(), "r");
    if (!f) return std::string();
    char buf[512] = {};
    if (!fgets(buf, sizeof(buf), f)) { fclose(f); return std::string(); }
    fclose(f);
    std::string v(buf);
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return v;
}

// Empty clears the choice - but writes the marker anyway, empty. "Start with a
// default mixer" is a deliberate answer and must not read as "never asked": the
// one-off migration below keys off the marker existing, and deleting it would
// let a stale autosave.bbp come back and re-set the very thing just cleared.
inline bool set_startup_preset_name(const std::string& name)
{
    mkdir(preset_dir().c_str(), 0755);
    FILE* f = fopen(startup_marker_path().c_str(), "w");
    if (!f) return false;
    if (!name.empty()) fprintf(f, "%s\n", name.c_str());
    fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
namespace detail {

inline void addf(std::string& out, const char* fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) out.append(buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1));
}

inline void write_eq(std::string& out, const char* prefix, int idx, const EqParams& p)
{
    addf(out, "%s.%d.eqon %d\n",   prefix, idx, p.on.load());
    addf(out, "%s.%d.preamp %.3f\n", prefix, idx, p.preamp_db.load());
    for (int k = 0; k < kEqBands; ++k)
        addf(out, "%s.%d.band.%d %.3f %.3f %.3f %d %d\n", prefix, idx, k,
             p.gain[k].load(), p.freq[k].load(), p.q[k].load(),
             p.type[k].load(), p.band_on[k].load());
}

// One band line, shared by every EQ block the format carries.
inline bool read_band(EqParams& p, int k, const char* val)
{
    if (k < 0 || k >= kEqBands) return false;
    float g = 0, f = 0, q = 0;
    int type = kEqPeak, on = 1;
    const int got = sscanf(val, "%f %f %f %d %d", &g, &f, &q, &type, &on);
    if (got < 3) return false;
    p.gain[k].store(clamp_finite(g, -24.0f, 24.0f, 0.0f));
    p.freq[k].store(clamp_finite(f, 10.0f, 24000.0f, kEqDefaultFreq[k]));
    p.q[k].store(clamp_finite(q, 0.1f, 20.0f, 1.0f));
    p.type[k].store(got >= 4 && type >= 0 && type < kEqTypeCount ? type : kEqPeak);
    p.band_on[k].store(got >= 5 ? (on ? 1 : 0) : 1);
    return true;
}

// The voice changer, under whatever key prefix the caller uses: "strip.0.fx"
// in a preset, plain "fx" in a per-device strip snapshot.
inline void write_fx(std::string& out, const std::string& kp, const VoiceFx& p)
{
    addf(out, "%son %d\n",          kp.c_str(), p.on.load());
    addf(out, "%spitch %.3f\n",     kp.c_str(), p.pitch.load());
    addf(out, "%sformant %d %.3f\n", kp.c_str(), p.formant_on.load(), p.formant.load());
    addf(out, "%sdrive %.3f\n",     kp.c_str(), p.drive.load());
    addf(out, "%sring %.3f %.4f\n", kp.c_str(), p.ring_hz.load(), p.ring_mix.load());
    addf(out, "%scrush %d %d\n",    kp.c_str(), p.bits.load(), p.downsample.load());
    addf(out, "%secho %.3f %.4f %.4f\n", kp.c_str(),
         p.echo_ms.load(), p.echo_fb.load(), p.echo_mix.load());
    addf(out, "%schorus %.3f %.4f %.4f\n", kp.c_str(),
         p.chorus_ms.load(), p.chorus_hz.load(), p.chorus_mix.load());
    addf(out, "%sreverb %.4f %.4f %.4f\n", kp.c_str(),
         p.reverb_size.load(), p.reverb_damp.load(), p.reverb_mix.load());
    addf(out, "%stune %d %.2f %.4f %d %d\n", kp.c_str(), p.tune_on.load(),
         p.tune_speed_ms.load(), p.tune_amount.load(),
         p.tune_key.load(), p.tune_scale.load());
    addf(out, "%sgain %.3f\n",      kp.c_str(), p.gain_db.load());
}

// `what` is the part of the key after the prefix: "on", "pitch", "ring", ...
inline bool read_fx(VoiceFx& p, const char* what, const char* val)
{
    float a = 0, b = 0, c = 0;
    int   ia = 0, ib = 0;
    if      (!std::strcmp(what, "on"))    p.on.store(atoi(val) ? 1 : 0);
    else if (!std::strcmp(what, "pitch")) p.pitch.store(clamp_finite(atof(val), -12.0f, 12.0f, 0.0f));
    else if (!std::strcmp(what, "formant")) {
        if (sscanf(val, "%d %f", &ia, &a) != 2) return false;
        p.formant_on.store(ia ? 1 : 0);
        p.formant.store(clamp_finite(a, -12.0f, 12.0f, 0.0f));
    }
    else if (!std::strcmp(what, "drive")) p.drive.store(clamp_finite(atof(val), 0.0f, 10.0f, 0.0f));
    else if (!std::strcmp(what, "gain"))  p.gain_db.store(clamp_finite(atof(val), -24.0f, 24.0f, 0.0f));
    else if (!std::strcmp(what, "ring")) {
        if (sscanf(val, "%f %f", &a, &b) != 2) return false;
        p.ring_hz.store(clamp_finite(a, 0.0f, 2000.0f, 0.0f));
        p.ring_mix.store(clamp_finite(b, 0.0f, 1.0f, 0.0f));
    }
    else if (!std::strcmp(what, "crush")) {
        if (sscanf(val, "%d %d", &ia, &ib) != 2) return false;
        p.bits.store(ia <= 0 ? 0 : (ia < 2 ? 2 : (ia > 15 ? 15 : ia)));
        p.downsample.store(ib < 1 ? 1 : (ib > 64 ? 64 : ib));
    }
    else if (!std::strcmp(what, "echo")) {
        if (sscanf(val, "%f %f %f", &a, &b, &c) != 3) return false;
        p.echo_ms.store(clamp_finite(a, 0.0f, 1000.0f, 0.0f));
        p.echo_fb.store(clamp_finite(b, 0.0f, 0.95f, 0.0f));
        p.echo_mix.store(clamp_finite(c, 0.0f, 1.0f, 0.0f));
    }
    else if (!std::strcmp(what, "chorus")) {
        if (sscanf(val, "%f %f %f", &a, &b, &c) != 3) return false;
        p.chorus_ms.store(clamp_finite(a, 0.0f, 12.0f, 0.0f));
        p.chorus_hz.store(clamp_finite(b, 0.0f, 8.0f, 0.0f));
        p.chorus_mix.store(clamp_finite(c, 0.0f, 1.0f, 0.0f));
    }
    else if (!std::strcmp(what, "reverb")) {
        if (sscanf(val, "%f %f %f", &a, &b, &c) != 3) return false;
        p.reverb_size.store(clamp_finite(a, 0.0f, 1.0f, 0.5f));
        p.reverb_damp.store(clamp_finite(b, 0.0f, 1.0f, 0.5f));
        p.reverb_mix.store(clamp_finite(c, 0.0f, 1.0f, 0.0f));
    }
    else if (!std::strcmp(what, "tune")) {
        int on = 0, key = 0, sc = 0;
        if (sscanf(val, "%d %f %f %d %d", &on, &a, &b, &key, &sc) != 5) return false;
        p.tune_on.store(on ? 1 : 0);
        p.tune_speed_ms.store(clamp_finite(a, 0.0f, 400.0f, 40.0f));
        p.tune_amount.store(clamp_finite(b, 0.0f, 1.0f, 1.0f));
        p.tune_key.store(key < 0 ? 0 : (key > 11 ? 11 : key));
        p.tune_scale.store(sc < 0 ? 0 : (sc > 2 ? 2 : sc));
    }
    else return false;
    return true;
}

// Anything the file did not mention goes back to its default, so a preset
// written by an older version fully determines the state rather than leaving
// the tail of whatever curve happened to be loaded before.
inline void reset_unseen(EqParams& p, const bool* seen, bool preamp_seen)
{
    for (int k = 0; k < kEqBands; ++k) {
        if (seen[k]) continue;
        p.gain[k].store(0.0f);
        p.freq[k].store(kEqDefaultFreq[k]);
        p.q[k].store(1.0f);
        p.type[k].store(kEqPeak);
        p.band_on[k].store(1);
    }
    if (!preamp_seen) p.preamp_db.store(0.0f);
}

} // namespace detail

// ---------------------------------------------------------------------------
inline std::string preset_serialize(const Shared* s)
{
    std::string out;
    out.reserve(16384);
    detail::addf(out, "betterbanana-preset %d\n", kPresetVersion);

    char hw[kHwStrips][kNameLen], bo[kPhysBuses][kNameLen];
    char hwd[kHwStrips][kNameLen], bod[kPhysBuses][kNameLen];
    uint32_t seq = 0;
    bool got = false;
    for (int t = 0; t < 16 && !got; ++t)
        got = routing_read(s->routing, seq, hw, bo, hwd, bod);
    if (!got) {
        std::memset(hw, 0, sizeof(hw)); std::memset(bo, 0, sizeof(bo));
        std::memset(hwd, 0, sizeof(hwd)); std::memset(bod, 0, sizeof(bod));
    }

    for (int i = 0; i < kStrips; ++i) {
        const StripParams& p = s->strip[i];
        detail::addf(out, "strip.%d.gain %.3f\n", i, p.gain_db.load());
        detail::addf(out, "strip.%d.mute %d\n", i, p.mute.load());
        detail::addf(out, "strip.%d.solo %d\n", i, p.solo.load());
        detail::addf(out, "strip.%d.mono %d\n", i, p.mono.load());
        detail::addf(out, "strip.%d.monosrc %d\n", i, p.mono_source.load());
        detail::addf(out, "strip.%d.limit %.3f\n", i, p.limit_db.load());
        detail::addf(out, "strip.%d.delay %.3f\n", i, p.delay_ms.load());
        detail::addf(out, "strip.%d.gate %.3f\n", i, p.gate.load());
        detail::addf(out, "strip.%d.comp %.3f\n", i, p.comp.load());
        detail::addf(out, "strip.%d.aud %.3f\n", i, p.audibility.load());
        detail::addf(out, "strip.%d.eq %.3f %.3f %.3f\n", i,
                     p.eq_low.load(), p.eq_mid.load(), p.eq_high.load());
        detail::addf(out, "strip.%d.pan %.4f %.4f\n", i, p.pan_x.load(), p.pan_y.load());
        detail::addf(out, "strip.%d.buses", i);
        for (int b = 0; b < kBuses; ++b) detail::addf(out, " %d", p.bus_on[b].load());
        out += "\n";
        detail::addf(out, "strip.%d.duck %d %.3f\n", i, p.duck_key.load(), p.duck_depth_db.load());
        detail::addf(out, "strip.%d.send", i);
        for (int b = 0; b < kBuses; ++b) detail::addf(out, " %.3f", p.send_db[b].load());
        out += "\n";
        detail::write_eq(out, "strip", i, p.eq);
        detail::write_fx(out, "strip." + std::to_string(i) + ".fx", p.fx);
        if (i < kHwStrips) {
            detail::addf(out, "strip.%d.device %s\n", i, hw[i]);
            if (hwd[i][0]) detail::addf(out, "strip.%d.devicedesc %s\n", i, hwd[i]);
        }
    }

    for (int b = 0; b < kBuses; ++b) {
        const BusParams& p = s->bus[b];
        detail::addf(out, "bus.%d.gain %.3f\n", b, p.gain_db.load());
        detail::addf(out, "bus.%d.mute %d\n", b, p.mute.load());
        detail::addf(out, "bus.%d.mono %d\n", b, p.mono.load());
        detail::addf(out, "bus.%d.mode %d\n", b, p.mode.load());
        detail::addf(out, "bus.%d.delay %.3f\n", b, p.delay_ms.load());
        detail::addf(out, "bus.%d.prefader %d\n", b, p.prefader.load());
        detail::addf(out, "bus.%d.autolevel %d %.3f %.3f %.3f\n", b, p.al_on.load(),
                     p.al_target.load(), p.al_max_boost.load(), p.al_max_cut.load());
        // "bus.N.eq" is the v1/v2 spelling of the block's on/off flag; it stays
        // so an old preset and a new one mean the same thing.
        detail::addf(out, "bus.%d.eq %d\n", b, p.eq.on.load());
        detail::addf(out, "bus.%d.preamp %.3f\n", b, p.eq.preamp_db.load());
        for (int k = 0; k < kEqBands; ++k)
            detail::addf(out, "bus.%d.band.%d %.3f %.3f %.3f %d %d\n", b, k,
                         p.eq.gain[k].load(), p.eq.freq[k].load(), p.eq.q[k].load(),
                         p.eq.type[k].load(), p.eq.band_on[k].load());
        if (b < kPhysBuses) {
            detail::addf(out, "bus.%d.device %s\n", b, bo[b]);
            if (bod[b][0]) detail::addf(out, "bus.%d.devicedesc %s\n", b, bod[b]);
        }
    }

    detail::addf(out, "duck %d %.3f %.3f %.3f\n", s->duck_enabled.load(),
                 s->duck_threshold_db.load(), s->duck_attack_ms.load(),
                 s->duck_release_ms.load());
    detail::addf(out, "stream.guard %d\n", s->stream_guard_mode.load());
    detail::addf(out, "rec.source_bus %d\n", s->rec.source_bus.load());
    detail::addf(out, "rec.gain %.3f\n", s->rec.gain_db.load());
    detail::addf(out, "rec.loop %d\n", s->rec.loop.load());
    out += "rec.buses";
    for (int b = 0; b < kBuses; ++b) detail::addf(out, " %d", s->rec.bus_on[b].load());
    out += "\n";

    char lstrip[kStrips][kLabelLen], lbus[kBuses][kLabelLen];
    bool lok = false;
    for (int t = 0; t < 16 && !lok; ++t) lok = labels_read(s->labels, lstrip, lbus);
    if (lok) {
        for (int i = 0; i < kStrips; ++i)
            if (lstrip[i][0]) detail::addf(out, "label.strip.%d %s\n", i, lstrip[i]);
        for (int b = 0; b < kBuses; ++b)
            if (lbus[b][0]) detail::addf(out, "label.bus.%d %s\n", b, lbus[b]);
    }

    VbanOutCfg vout[kVbanStreams] = {};
    VbanInCfg  vin [kVbanStreams] = {};
    bool vok = false;
    for (int t = 0; t < 16 && !vok; ++t) vok = vban_read(s->vban, vout, vin);
    if (vok) {
        for (int i = 0; i < kVbanStreams; ++i) {
            const VbanOutCfg& o = vout[i];
            detail::addf(out, "vban.out.%d %d %d %d %d %s\n", i, o.enabled, o.source_bus,
                         o.port, o.rate, o.name);
            detail::addf(out, "vban.out.%d.host %s\n", i, o.host);
            const VbanInCfg& n = vin[i];
            detail::addf(out, "vban.in.%d %d %d %d %s\n", i, n.enabled, n.port, n.rate, n.name);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Applies preset text onto the live shared state. Bumps the seqlocks so the
// engine picks up device assignment and VBAN changes on its next control poll.
inline bool preset_deserialize(Shared* s, const std::string& text)
{
    if (!s) return false;
    int ver = 0;
    if (sscanf(text.c_str(), "betterbanana-preset %d", &ver) != 1 || ver > kPresetVersion)
        return false;

    char hw[kHwStrips][kNameLen] = {}, out[kPhysBuses][kNameLen] = {};
    char hwd[kHwStrips][kNameLen] = {}, outd[kPhysBuses][kNameLen] = {};
    bool touched_routing = false;

    char lstrip[kStrips][kLabelLen] = {}, lbus[kBuses][kLabelLen] = {};
    VbanOutCfg vout[kVbanStreams] = {};
    VbanInCfg  vin [kVbanStreams] = {};
    for (int i = 0; i < kVbanStreams; ++i) {
        vout[i].source_bus = kPhysBuses;
        vout[i].port = 6980 + i; vout[i].channels = 2; vout[i].rate = 48000;
        std::snprintf(vout[i].name, sizeof(vout[i].name), "Stream%d", i + 1);
        vin[i].port = 6980 + i; vin[i].channels = 2; vin[i].rate = 48000;
        std::snprintf(vin[i].name, sizeof(vin[i].name), "Stream%d", i + 1);
    }

    bool bus_band_seen[kBuses][kEqBands] = {}, bus_eq_seen[kBuses] = {}, bus_pre_seen[kBuses] = {};
    bool bus_mode_seen[kBuses] = {};
    bool bus_delay_seen[kBuses] = {}, str_delay_seen[kStrips] = {};
    bool str_band_seen[kStrips][kEqBands] = {}, str_eq_seen[kStrips] = {}, str_pre_seen[kStrips] = {};
    bool str_fx_seen[kStrips] = {};
    bool str_seen[kStrips] = {};   // every preset writes strip.N.gain for each strip it has
    bool str_send_seen[kStrips] = {}, bus_pf_seen[kBuses] = {}, bus_al_seen[kBuses] = {};
    bool guard_seen = false;

    size_t pos = text.find('\n');
    pos = pos == std::string::npos ? text.size() : pos + 1;

    char line[512];
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const size_t len = nl - pos;
        if (len == 0 || len >= sizeof(line)) { pos = nl + 1; continue; }
        std::memcpy(line, text.data() + pos, len);
        line[len] = 0;
        pos = nl + 1;

        size_t l = len;
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        char* sp = std::strchr(line, ' ');
        if (!sp) continue;
        *sp = 0;
        const char* key = line;
        const char* val = sp + 1;

        // Parse strictly non-negative decimal integer index so keys like
        // strip.-1.gain can never write before array start.
        auto parse_idx = [](const char* p, long& v, char*& endp) {
            if (!std::isdigit((unsigned char)*p)) return false;
            errno = 0;
            v = std::strtol(p, &endp, 10);
            return errno != ERANGE && endp != p && v >= 0 && v <= INT_MAX;
        };

        // sscanf reports assigned fields, not literal matches, so
        // sscanf("strip.0.mute", "strip.%d.gain", &i) also returns 1. Match
        // keys exactly instead: fixed prefix, non-negative integer, fixed suffix.
        auto keyed = [&](const char* prefix, const char* suffix, int& idx) {
            const size_t plen = std::strlen(prefix);
            if (std::strncmp(key, prefix, plen) != 0) return false;
            long v = 0; char* endp = nullptr;
            if (!parse_idx(key + plen, v, endp)) return false;
            if (std::strcmp(endp, suffix) != 0) return false;
            idx = (int)v;
            return true;
        };
        // Like keyed(), but hands back whatever follows a fixed middle - used by
        // the voice changer, whose keys share one prefix and vary after it.
        auto keyed_rest = [&](const char* prefix, const char* mid, int& idx,
                              const char*& rest) {
            const size_t plen = std::strlen(prefix);
            if (std::strncmp(key, prefix, plen) != 0) return false;
            long v = 0; char* endp = nullptr;
            if (!parse_idx(key + plen, v, endp)) return false;
            const size_t mlen = std::strlen(mid);
            if (std::strncmp(endp, mid, mlen) != 0) return false;
            idx = (int)v;
            rest = endp + mlen;
            return true;
        };
        auto keyed2 = [&](const char* prefix, const char* mid, const char* suffix,
                          int& idx, int& jdx) {
            const size_t plen = std::strlen(prefix);
            if (std::strncmp(key, prefix, plen) != 0) return false;
            long v = 0; char* endp = nullptr;
            if (!parse_idx(key + plen, v, endp)) return false;
            const size_t mlen = std::strlen(mid);
            if (std::strncmp(endp, mid, mlen) != 0) return false;
            long w = 0; char* end2 = nullptr;
            if (!parse_idx(endp + mlen, w, end2)) return false;
            if (std::strcmp(end2, suffix) != 0) return false;
            idx = (int)v; jdx = (int)w;
            return true;
        };

        int i = 0, k = 0;
        float a = 0, b = 0, c = 0;
        int ia = 0, ib = 0, ic = 0, id = 0;
        const char* rest = nullptr;

        if      (keyed_rest("strip.", ".fx", i, rest) && i < kStrips) {
            if (detail::read_fx(s->strip[i].fx, rest, val)) str_fx_seen[i] = true;
        }
        else if (keyed("strip.", ".gain", i) && i < kStrips) {
            s->strip[i].gain_db.store(clamp_finite(atof(val), -60.0f, 12.0f, 0.0f));
            str_seen[i] = true;
        }
        else if (keyed("strip.", ".mute", i) && i < kStrips) s->strip[i].mute.store(atoi(val) ? 1 : 0);
        else if (keyed("strip.", ".solo", i) && i < kStrips) s->strip[i].solo.store(atoi(val) ? 1 : 0);
        else if (keyed("strip.", ".monosrc", i) && i < kStrips) s->strip[i].mono_source.store(atoi(val) ? 1 : 0);
        else if (keyed("strip.", ".mono", i) && i < kStrips) s->strip[i].mono.store(atoi(val) ? 1 : 0);
        else if (keyed("strip.", ".limit", i) && i < kStrips) s->strip[i].limit_db.store(clamp_finite(atof(val), -24.0f, 12.0f, 12.0f));
        else if (keyed("strip.", ".delay", i) && i < kStrips) {
            s->strip[i].delay_ms.store(clamp_delay(atof(val)));
            str_delay_seen[i] = true;
        }
        else if (keyed("strip.", ".gate", i) && i < kStrips) s->strip[i].gate.store(clamp_finite(atof(val), 0.0f, 10.0f, 0.0f));
        else if (keyed("strip.", ".comp", i) && i < kStrips) s->strip[i].comp.store(clamp_finite(atof(val), 0.0f, 10.0f, 0.0f));
        else if (keyed("strip.", ".aud",  i) && i < kStrips) s->strip[i].audibility.store(clamp_finite(atof(val), 0.0f, 10.0f, 0.0f));
        else if (keyed("strip.", ".eqon", i) && i < kStrips) {
            s->strip[i].eq.on.store(atoi(val) ? 1 : 0);
            str_eq_seen[i] = true;
        }
        else if (keyed("strip.", ".preamp", i) && i < kStrips) {
            s->strip[i].eq.preamp_db.store(clamp_finite(atof(val), -24.0f, 12.0f, 0.0f));
            str_pre_seen[i] = true;
            str_eq_seen[i] = true;
        }
        else if (keyed2("strip.", ".band.", "", i, k) && i < kStrips && k < kEqBands) {
            if (detail::read_band(s->strip[i].eq, k, val)) {
                str_band_seen[i][k] = true;
                str_eq_seen[i] = true;
            }
        }
        else if (keyed("strip.", ".eq",   i) && i < kStrips) {
            if (sscanf(val, "%f %f %f", &a, &b, &c) == 3) {
                s->strip[i].eq_low.store(clamp_finite(a, -12.0f, 12.0f, 0.0f));
                s->strip[i].eq_mid.store(clamp_finite(b, -12.0f, 12.0f, 0.0f));
                s->strip[i].eq_high.store(clamp_finite(c, -12.0f, 12.0f, 0.0f));
            }
        }
        else if (keyed("strip.", ".pan", i) && i < kStrips) {
            if (sscanf(val, "%f %f", &a, &b) == 2) {
                s->strip[i].pan_x.store(clamp_finite(a, -1.0f, 1.0f, 0.0f));
                s->strip[i].pan_y.store(clamp_finite(b, -1.0f, 1.0f, 0.0f));
            }
        }
        else if (keyed("strip.", ".buses", i) && i < kStrips) {
            int v[kBuses] = {};
            const int got = sscanf(val, "%d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4]);
            for (int x = 0; x < got && x < kBuses; ++x) s->strip[i].bus_on[x].store(v[x] ? 1 : 0);
        }
        else if (keyed("strip.", ".send", i) && i < kStrips) {
            float v[kBuses] = {};
            const int got = sscanf(val, "%f %f %f %f %f", &v[0], &v[1], &v[2], &v[3], &v[4]);
            for (int x = 0; x < got && x < kBuses; ++x) s->strip[i].send_db[x].store(clamp_send(v[x]));
            // A short line leaves the rest at unity rather than at a leftover.
            for (int x = got < 0 ? 0 : got; x < kBuses; ++x) s->strip[i].send_db[x].store(0.0f);
            str_send_seen[i] = true;
        }
        else if (keyed("strip.", ".devicedesc", i) && i < kHwStrips) {
            snprintf(hwd[i], kNameLen, "%s", val); touched_routing = true;
        }
        else if (keyed("strip.", ".device", i) && i < kHwStrips) {
            snprintf(hw[i], kNameLen, "%s", val); touched_routing = true;
        }
        else if (keyed("strip.", ".duck", i) && i < kStrips) {
            int on = 0; float depth = 0;
            if (sscanf(val, "%d %f", &on, &depth) == 2) {
                s->strip[i].duck_key.store(on ? 1 : 0);
                s->strip[i].duck_depth_db.store(clamp_finite(depth, -60.0f, 0.0f, 0.0f));
            }
        }
        else if (keyed2("bus.", ".band.", "", i, k) && i < kBuses && k < kEqBands) {
            if (detail::read_band(s->bus[i].eq, k, val)) {
                bus_band_seen[i][k] = true;
                bus_eq_seen[i] = true;
            }
        }
        else if (keyed("bus.", ".preamp", i) && i < kBuses) {
            s->bus[i].eq.preamp_db.store(clamp_finite(atof(val), -24.0f, 12.0f, 0.0f));
            bus_pre_seen[i] = true;
            bus_eq_seen[i] = true;
        }
        else if (keyed("bus.", ".gain", i) && i < kBuses) s->bus[i].gain_db.store(clamp_finite(atof(val), -60.0f, 12.0f, 0.0f));
        else if (keyed("bus.", ".mute", i) && i < kBuses) s->bus[i].mute.store(atoi(val) ? 1 : 0);
        else if (keyed("bus.", ".mono", i) && i < kBuses) s->bus[i].mono.store(atoi(val) ? 1 : 0);
        else if (keyed("bus.", ".delay", i) && i < kBuses) {
            s->bus[i].delay_ms.store(clamp_delay(atof(val)));
            bus_delay_seen[i] = true;
        }
        else if (keyed("bus.", ".prefader", i) && i < kBuses) {
            s->bus[i].prefader.store(atoi(val) ? 1 : 0);
            bus_pf_seen[i] = true;
        }
        else if (keyed("bus.", ".autolevel", i) && i < kBuses) {
            int on = 0; float t = 0, up = 0, dn = 0;
            if (sscanf(val, "%d %f %f %f", &on, &t, &up, &dn) == 4) {
                BusParams& bp = s->bus[i];
                bp.al_on.store(on ? 1 : 0);
                bp.al_target.store(clamp_finite(t, kAlTargetMin, kAlTargetMax, kAlDefaultTarget));
                bp.al_max_boost.store(clamp_finite(up, 0.0f, kAlRangeMax, kAlDefaultBoost));
                bp.al_max_cut.store(clamp_finite(dn, 0.0f, kAlRangeMax, kAlDefaultCut));
                bus_al_seen[i] = true;
            }
        }
        else if (keyed("bus.", ".mode", i) && i < kBuses) {
            const int m = atoi(val);
            s->bus[i].mode.store(m >= 0 && m < kBusModeCount ? m : kBusNormal);
            bus_mode_seen[i] = true;
        }
        else if (keyed("bus.", ".eq",   i) && i < kBuses) {
            s->bus[i].eq.on.store(atoi(val) ? 1 : 0);
            bus_eq_seen[i] = true;
        }
        else if (keyed("bus.", ".devicedesc", i) && i < kPhysBuses) {
            snprintf(outd[i], kNameLen, "%s", val); touched_routing = true;
        }
        else if (keyed("bus.", ".device", i) && i < kPhysBuses) {
            snprintf(out[i], kNameLen, "%s", val); touched_routing = true;
        }
        else if (!std::strcmp(key, "duck")) {
            int on = 0; float thr = 0, at = 0, rel = 0;
            if (sscanf(val, "%d %f %f %f", &on, &thr, &at, &rel) == 4) {
                s->duck_enabled.store(on ? 1 : 0);
                s->duck_threshold_db.store(clamp_finite(thr, -80.0f, 0.0f, -34.0f));
                s->duck_attack_ms.store(clamp_finite(at, 1.0f, 500.0f, 12.0f));
                s->duck_release_ms.store(clamp_finite(rel, 10.0f, 5000.0f, 320.0f));
            }
        }
        else if (!std::strcmp(key, "stream.guard")) {
            const int m = atoi(val);
            s->stream_guard_mode.store(m >= kGuardModeOff && m <= kGuardModeOn ? m : kGuardModeOn);
            guard_seen = true;
        }
        else if (!std::strcmp(key, "rec.source_bus")) {
            const int b = atoi(val);
            s->rec.source_bus.store(b >= 0 && b < kBuses ? b : 0);
        }
        else if (!std::strcmp(key, "rec.gain")) s->rec.gain_db.store(clamp_finite(atof(val), -60.0f, 12.0f, 0.0f));
        else if (!std::strcmp(key, "rec.loop")) s->rec.loop.store(atoi(val) ? 1 : 0);
        else if (!std::strcmp(key, "rec.buses")) {
            int v[kBuses] = {};
            const int got = sscanf(val, "%d %d %d %d %d", &v[0], &v[1], &v[2], &v[3], &v[4]);
            for (int x = 0; x < got && x < kBuses; ++x) s->rec.bus_on[x].store(v[x] ? 1 : 0);
        }
        else if (keyed("label.strip.", "", i) && i < kStrips) {
            snprintf(lstrip[i], kLabelLen, "%s", val);
        }
        else if (keyed("label.bus.", "", i) && i < kBuses) {
            snprintf(lbus[i], kLabelLen, "%s", val);
        }
        else if (keyed("vban.out.", ".host", i) && i < kVbanStreams) {
            snprintf(vout[i].host, sizeof(vout[i].host), "%s", val);
        }
        else if (keyed("vban.out.", "", i) && i < kVbanStreams) {
            int off = 0;
            if (sscanf(val, "%d %d %d %d%n", &ia, &ib, &ic, &id, &off) >= 4) {
                VbanOutCfg& o = vout[i];
                o.enabled    = ia ? 1 : 0;
                o.source_bus = (ib >= 0 && ib < kBuses) ? ib : kPhysBuses;
                o.port       = (ic >= 1 && ic <= 65535) ? ic : (6980 + i);
                o.rate       = (id >= 8000 && id <= 192000) ? id : 48000;
                o.channels   = 2;
                const char* nm = val + off;
                while (*nm == ' ') ++nm;
                if (*nm) snprintf(o.name, sizeof(o.name), "%s", nm);
            }
        }
        else if (keyed("vban.in.", "", i) && i < kVbanStreams) {
            int off = 0;
            if (sscanf(val, "%d %d %d%n", &ia, &ib, &ic, &off) >= 3) {
                VbanInCfg& n = vin[i];
                n.enabled  = ia ? 1 : 0;
                n.port     = (ib >= 1 && ib <= 65535) ? ib : (6980 + i);
                n.rate     = (ic >= 8000 && ic <= 192000) ? ic : 48000;
                n.channels = 2;
                const char* nm = val + off;
                while (*nm == ' ') ++nm;
                if (*nm) snprintf(n.name, sizeof(n.name), "%s", nm);
            }
        }
    }

    for (int b = 0; b < kBuses; ++b) {
        if (bus_eq_seen[b]) detail::reset_unseen(s->bus[b].eq, bus_band_seen[b], bus_pre_seen[b]);
        else                eq_set_defaults(s->bus[b].eq);
        // A preset written before v8 describes no bus mode, so a bus goes back
        // to stereo rather than keeping a surround layout from a previous load
        // and quietly republishing a six-channel node.
        if (!bus_mode_seen[b]) s->bus[b].mode.store(kBusNormal);
        // A preset written before v9 describes no delay, so alignment clears
        // rather than being inherited from whatever was loaded before.
        if (!bus_delay_seen[b]) s->bus[b].delay_ms.store(0.0f);
        // Before v10 there were no pre-fader buses and no auto-level: an old
        // preset must sound exactly as it did, whatever was loaded before it.
        if (!bus_pf_seen[b]) s->bus[b].prefader.store(0);
        if (!bus_al_seen[b]) {
            s->bus[b].al_on.store(0);
            s->bus[b].al_target.store(kAlDefaultTarget);
            s->bus[b].al_max_boost.store(kAlDefaultBoost);
            s->bus[b].al_max_cut.store(kAlDefaultCut);
        }
    }
    if (!guard_seen) s->stream_guard_mode.store(kGuardModeOn);
    // A strip the preset does not describe did not exist when it was written
    // (VAIO3 arrived in protocol v15). It starts as a fresh engine starts it,
    // rather than keeping whatever the previous preset left there.
    for (int i = 0; i < kStrips; ++i)
        if (!str_seen[i]) strip_set_defaults(s->strip[i], i);
    for (int i = 0; i < kStrips; ++i)
        if (!str_send_seen[i])
            for (int b = 0; b < kBuses; ++b) s->strip[i].send_db[b].store(0.0f);
    for (int i = 0; i < kStrips; ++i)
        if (!str_delay_seen[i]) s->strip[i].delay_ms.store(0.0f);
    // A preset written before v3 describes no strip EQ at all, so every strip
    // block goes back to flat rather than keeping whatever was there.
    for (int i = 0; i < kStrips; ++i) {
        if (str_eq_seen[i]) detail::reset_unseen(s->strip[i].eq, str_band_seen[i], str_pre_seen[i]);
        else                eq_set_defaults(s->strip[i].eq);
        // Same for the voice changer: a preset written before v4 describes none,
        // so it must clear rather than leave one running from a previous load.
        if (!str_fx_seen[i]) fx_set_defaults(s->strip[i].fx);
    }

    ShmWriteLock lk;
    if (touched_routing) {
        routing_write_begin(s->routing);
        std::memcpy(s->routing.hw_in,        hw,   sizeof(hw));
        std::memcpy(s->routing.bus_out,      out,  sizeof(out));
        std::memcpy(s->routing.hw_in_desc,   hwd,  sizeof(hwd));
        std::memcpy(s->routing.bus_out_desc, outd, sizeof(outd));
        // Loading a preset is a request for the graph to match it, so every
        // endpoint it describes relinks even where the name is unchanged.
        // Reloading a preset is then a way to repair routing, which is what it
        // already looked like it did.
        for (int i = 0; i < kHwStrips;  ++i) ++s->routing.hw_in_gen[i];
        for (int b = 0; b < kPhysBuses; ++b) ++s->routing.bus_out_gen[b];
        routing_write_end(s->routing);
    }
    seqlock_write_begin(s->labels.seq);
    std::memcpy(s->labels.strip, lstrip, sizeof(lstrip));
    std::memcpy(s->labels.bus,   lbus,   sizeof(lbus));
    seqlock_write_end(s->labels.seq);

    seqlock_write_begin(s->vban.seq);
    std::memcpy(s->vban.out, vout, sizeof(vout));
    std::memcpy(s->vban.in,  vin,  sizeof(vin));
    seqlock_write_end(s->vban.seq);
    return true;
}

// ---------------------------------------------------------------------------
// Files. Written through a unique temporary and renamed into place: a crash or
// a full disk part-way through must not leave a truncated preset that silently
// comes up as a half-configured mixer.
// ---------------------------------------------------------------------------
inline bool write_file_atomic(const char* path, const std::string& text)
{
    std::string tmpl = std::string(path) + ".tmp.XXXXXX";
    const int fd = mkstemp(tmpl.data());
    if (fd < 0) return false;
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmpl.c_str()); return false; }
    const bool wrote = fwrite(text.data(), 1, text.size(), f) == text.size();
    const bool flushed = wrote && fflush(f) == 0 && fsync(fileno(f)) == 0;
    fclose(f);
    if (!flushed) { unlink(tmpl.c_str()); return false; }
    if (rename(tmpl.c_str(), path) != 0) { unlink(tmpl.c_str()); return false; }
    return true;
}

inline bool read_file(const char* path, std::string& text)
{
    FILE* f = fopen(path, "r");
    if (!f) return false;
    text.clear();
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);
    return true;
}

inline bool save_preset(const Shared* s, const char* path)
{
    return write_file_atomic(path, preset_serialize(s));
}

inline bool load_preset(Shared* s, const char* path)
{
    std::string text;
    if (!read_file(path, text)) return false;
    return preset_deserialize(s, text);
}

// ---------------------------------------------------------------------------
// Per-device strip settings.
//
// Opt-in only: nothing is written unless you ask for it. Once a device has a
// snapshot, pointing a strip at that device restores the processing you set up
// for it - the microphone's gate, compressor, EQ and level travel with the
// microphone, the way a bus's headphone correction travels with the headphones.
// Bus assignment is deliberately NOT included: which buses a strip feeds is a
// property of the mix, not of what is plugged in.
// ---------------------------------------------------------------------------
inline std::string path_escape(const std::string& s)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char ch : s) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '_') {
            out += (char)ch;
        } else {
            out += '%';
            out += hex[ch >> 4];
            out += hex[ch & 15];
        }
    }
    return out;
}

inline std::string device_dir() { return preset_dir() + "/devices"; }

inline std::string device_strip_path(const std::string& node)
{
    return device_dir() + "/" + path_escape(node) + ".strip";
}

inline std::string strip_serialize(const StripParams& p)
{
    std::string out;
    detail::addf(out, "betterbanana-strip %d\n", kPresetVersion);
    detail::addf(out, "gain %.3f\n", p.gain_db.load());
    detail::addf(out, "mute %d\n", p.mute.load());
    detail::addf(out, "solo %d\n", p.solo.load());
    detail::addf(out, "mono %d\n", p.mono.load());
    detail::addf(out, "monosrc %d\n", p.mono_source.load());
    detail::addf(out, "limit %.3f\n", p.limit_db.load());
    detail::addf(out, "delay %.3f\n", p.delay_ms.load());
    detail::addf(out, "gate %.3f\n", p.gate.load());
    detail::addf(out, "comp %.3f\n", p.comp.load());
    detail::addf(out, "aud %.3f\n", p.audibility.load());
    detail::addf(out, "tone %.3f %.3f %.3f\n",
                 p.eq_low.load(), p.eq_mid.load(), p.eq_high.load());
    detail::addf(out, "pan %.4f %.4f\n", p.pan_x.load(), p.pan_y.load());
    detail::addf(out, "duck %d %.3f\n", p.duck_key.load(), p.duck_depth_db.load());
    detail::addf(out, "eqon %d\n", p.eq.on.load());
    detail::addf(out, "preamp %.3f\n", p.eq.preamp_db.load());
    for (int k = 0; k < kEqBands; ++k)
        detail::addf(out, "band.%d %.3f %.3f %.3f %d %d\n", k,
                     p.eq.gain[k].load(), p.eq.freq[k].load(), p.eq.q[k].load(),
                     p.eq.type[k].load(), p.eq.band_on[k].load());
    detail::write_fx(out, "fx", p.fx);
    return out;
}

inline bool strip_deserialize(StripParams& p, const std::string& text)
{
    int ver = 0;
    if (sscanf(text.c_str(), "betterbanana-strip %d", &ver) != 1 || ver > kPresetVersion)
        return false;

    bool band_seen[kEqBands] = {}, preamp_seen = false, eqon_seen = false, delay_seen = false, fx_seen = false;
    size_t pos = text.find('\n');
    pos = pos == std::string::npos ? text.size() : pos + 1;

    char line[512];
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const size_t len = nl - pos;
        if (len == 0 || len >= sizeof(line)) { pos = nl + 1; continue; }
        std::memcpy(line, text.data() + pos, len);
        line[len] = 0;
        pos = nl + 1;

        size_t l = len;
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        char* sp = std::strchr(line, ' ');
        if (!sp) continue;
        *sp = 0;
        const char* key = line;
        const char* val = sp + 1;
        float a = 0, b = 0, c = 0;

        if      (!std::strcmp(key, "gain"))    p.gain_db.store(clamp_finite(atof(val), -60.0f, 12.0f, 0.0f));
        else if (!std::strcmp(key, "mute"))    p.mute.store(atoi(val) ? 1 : 0);
        else if (!std::strcmp(key, "solo"))    p.solo.store(atoi(val) ? 1 : 0);
        else if (!std::strcmp(key, "mono"))    p.mono.store(atoi(val) ? 1 : 0);
        else if (!std::strcmp(key, "monosrc")) p.mono_source.store(atoi(val) ? 1 : 0);
        else if (!std::strcmp(key, "limit"))   p.limit_db.store(clamp_finite(atof(val), -24.0f, 12.0f, 12.0f));
        else if (!std::strcmp(key, "delay"))   { p.delay_ms.store(clamp_delay(atof(val))); delay_seen = true; }
        else if (!std::strcmp(key, "gate"))    p.gate.store(clamp_finite(atof(val), 0.0f, 10.0f, 0.0f));
        else if (!std::strcmp(key, "comp"))    p.comp.store(clamp_finite(atof(val), 0.0f, 10.0f, 0.0f));
        else if (!std::strcmp(key, "aud"))     p.audibility.store(clamp_finite(atof(val), 0.0f, 10.0f, 0.0f));
        else if (!std::strcmp(key, "eqon"))    { p.eq.on.store(atoi(val) ? 1 : 0); eqon_seen = true; }
        else if (!std::strcmp(key, "preamp"))  { p.eq.preamp_db.store(clamp_finite(atof(val), -24.0f, 12.0f, 0.0f)); preamp_seen = true; }
        else if (!std::strcmp(key, "tone")) {
            if (sscanf(val, "%f %f %f", &a, &b, &c) == 3) {
                p.eq_low.store(clamp_finite(a, -12.0f, 12.0f, 0.0f));
                p.eq_mid.store(clamp_finite(b, -12.0f, 12.0f, 0.0f));
                p.eq_high.store(clamp_finite(c, -12.0f, 12.0f, 0.0f));
            }
        }
        else if (!std::strcmp(key, "pan")) {
            if (sscanf(val, "%f %f", &a, &b) == 2) {
                p.pan_x.store(clamp_finite(a, -1.0f, 1.0f, 0.0f));
                p.pan_y.store(clamp_finite(b, -1.0f, 1.0f, 0.0f));
            }
        }
        else if (!std::strcmp(key, "duck")) {
            int on = 0; float depth = 0;
            if (sscanf(val, "%d %f", &on, &depth) == 2) {
                p.duck_key.store(on ? 1 : 0);
                p.duck_depth_db.store(clamp_finite(depth, -60.0f, 0.0f, 0.0f));
            }
        }
        else if (!std::strncmp(key, "band.", 5) && std::isdigit((unsigned char)key[5])) {
            errno = 0;
            char* endp = nullptr;
            const long kv = std::strtol(key + 5, &endp, 10);
            if (errno != ERANGE && endp && *endp == 0 && kv >= 0 && kv < kEqBands) {
                const int k = (int)kv;
                if (detail::read_band(p.eq, k, val)) band_seen[k] = true;
            }
        }
        else if (!std::strncmp(key, "fx", 2)) {
            if (detail::read_fx(p.fx, key + 2, val)) fx_seen = true;
        }
    }
    if (!delay_seen) p.delay_ms.store(0.0f);
    if (!eqon_seen)  p.eq.on.store(0);
    detail::reset_unseen(p.eq, band_seen, preamp_seen);
    if (!fx_seen) fx_set_defaults(p.fx);
    return true;
}

inline bool has_strip_for_device(const std::string& node)
{
    if (node.empty()) return false;
    return access(device_strip_path(node).c_str(), R_OK) == 0;
}

inline bool save_strip_for_device(const Shared* s, int strip, const std::string& node)
{
    if (!s || node.empty() || strip < 0 || strip >= kStrips) return false;
    mkdir(preset_dir().c_str(), 0755);
    mkdir(device_dir().c_str(), 0755);
    return write_file_atomic(device_strip_path(node).c_str(),
                             strip_serialize(s->strip[strip]));
}

inline bool load_strip_for_device(Shared* s, int strip, const std::string& node)
{
    if (!s || node.empty() || strip < 0 || strip >= kStrips) return false;
    std::string text;
    if (!read_file(device_strip_path(node).c_str(), text)) return false;
    return strip_deserialize(s->strip[strip], text);
}

inline bool forget_strip_for_device(const std::string& node)
{
    if (node.empty()) return false;
    return unlink(device_strip_path(node).c_str()) == 0;
}

// ---------------------------------------------------------------------------
// One-off migration off the old behaviour, where the engine saved the session
// on exit and reloaded it on start. Presets are explicit now, so the last
// automatic save becomes an ordinary preset and the startup choice: upgrading
// must not silently come up with a default mixer. Runs once - afterwards a
// startup marker exists, and the old file is kept under a new name.
// ---------------------------------------------------------------------------
inline bool migrate_autosave(std::string* saved_as = nullptr)
{
    const std::string old = preset_dir() + "/autosave.bbp";
    if (access(startup_marker_path().c_str(), F_OK) == 0) return false;
    std::string text;
    if (!read_file(old.c_str(), text) || text.empty()) return false;

    const std::string name = "Previous session";
    mkdir(preset_dir().c_str(), 0755);
    mkdir(presets_path().c_str(), 0755);
    if (!write_file_atomic(preset_path_for(name).c_str(), text)) return false;
    if (!set_startup_preset_name(name)) return false;
    rename(old.c_str(), (old + ".migrated").c_str());
    if (saved_as) *saved_as = name;
    return true;
}

} // namespace bb
