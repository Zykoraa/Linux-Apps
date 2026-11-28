// betterbanana - shared state between engine and GUI.
//
// A single POSIX shared-memory segment carries everything. Continuous
// parameters are plain atomics the GUI writes and the realtime thread reads
// (relaxed ordering is fine: a fader landing a cycle late is inaudible).
// Device assignments are strings, so they sit behind a seqlock and are polled
// off the realtime thread.
#pragma once

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace bb {

constexpr uint32_t kMagic      = 0x42423031;   // 'BB01'
constexpr uint32_t kVersion    = 16;

// The segment every component maps. BB_SHM names another one, so a test
// engine (with its own PipeWire, see tests/isolated.sh) never touches the live
// mixer's state. Default is namespaced per-UID so another local user cannot
// collide with or pre-create it.
inline const char* shm_name()
{
    const char* e = std::getenv("BB_SHM");
    if (e && *e) return e;
    static char buf[64] = {};
    if (!buf[0])
        std::snprintf(buf, sizeof(buf), "/betterbanana.%u.state", (unsigned)geteuid());
    return buf;
}

// Per-user runtime directory for lock/socket files (never falls back to /tmp).
inline std::string shm_runtime_dir()
{
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    if (xdg && *xdg) return xdg;
    const char* xdg_state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    std::string base = (xdg_state && *xdg_state)
        ? std::string(xdg_state)
        : (std::string(home && *home ? home : ".") + "/.local/state");
    mkdir(base.c_str(), 0700);
    std::string app = base + "/betterbanana";
    mkdir(app.c_str(), 0700);
    std::string run = app + "/run";
    mkdir(run.c_str(), 0700);
    chmod(run.c_str(), 0700);
    return run;
}

inline std::string shm_lock_path(const char* suffix)
{
    const char* name = shm_name();
    std::string tag;
    for (const char* p = name; *p; ++p) {
        const unsigned char c = (unsigned char)*p;
        if (c == '/' && tag.empty()) continue;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') {
            tag += (char)c;
        } else {
            tag += '_';
        }
    }
    if (tag.empty()) tag = "betterbanana";
    return shm_runtime_dir() + "/" + tag + "." + suffix;
}

// Inter-process advisory lock serializing multi-writer SHM updates (seqlocks
// and command queue) so concurrent GUI / bb-ctl / engine writers cannot race.
struct ShmWriteLock {
    int fd = -1;
    explicit ShmWriteLock(const char* suffix = "shm.lock")
    {
        const std::string p = shm_lock_path(suffix);
        fd = open(p.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd >= 0) {
            while (flock(fd, LOCK_EX) < 0 && errno == EINTR) {}
        }
    }
    ~ShmWriteLock()
    {
        if (fd >= 0) {
            flock(fd, LOCK_UN);
            close(fd);
        }
    }
    ShmWriteLock(const ShmWriteLock&) = delete;
    ShmWriteLock& operator=(const ShmWriteLock&) = delete;
};

// Verifies an opened SHM descriptor belongs to the calling user, is private
// (mode 0600, no group/other bits), and is at least `min_size` bytes so mmap
// access cannot SIGBUS.
inline bool shm_validate_fd(int fd, size_t min_size, bool check_size = true)
{
    if (fd < 0) return false;
    struct stat st = {};
    if (fstat(fd, &st) != 0) return false;
    if (!S_ISREG(st.st_mode)) return false;
    if (st.st_uid != geteuid()) return false;
    if ((st.st_mode & 077) != 0) return false;
    if (check_size && (size_t)st.st_size < min_size) return false;
    return true;
}

// The null sink a screen share transmits. Audio played into it is inaudible in
// the room by design - it exists to be captured by something else - so it is a
// legitimate bus target but never somewhere to send an application's playback,
// and never something to time-align against: the people hearing it are not in
// the room, and delaying it only makes them wait.
constexpr const char* kStreamSinkName = "betterbanana_stream";

// A strip's send to a pre-fader bus (see BusParams::prefader), in dB. At or below
// kSendOffDb the send is off altogether.
constexpr float kSendOffDb = -60.0f;
constexpr float kSendMaxDb = 12.0f;

// Auto-level defaults and limits (engine/autolevel.h). -16 LUFS is where most
// streaming and voice platforms normalise, so a stream levelled there sits
// next to everyone else's without anyone reaching for a volume control.
constexpr float kAlDefaultTarget = -16.0f;
constexpr float kAlDefaultBoost  = 18.0f;
constexpr float kAlDefaultCut    = 12.0f;
constexpr float kAlTargetMin = -30.0f, kAlTargetMax = -6.0f;
constexpr float kAlRangeMax  = 24.0f;              // either direction

constexpr int kHwStrips   = 3;                 // Hardware Input 1..3
constexpr int kVirtStrips = 3;                 // BetterBanana VAIO, AUX, VAIO3
constexpr int kStrips     = kHwStrips + kVirtStrips;
// Strip indices of the virtual inputs. VAIO3 was added after AUX rather than
// before it, so every index a preset, a script or a keybind already names
// keeps its meaning.
constexpr int kVaioStrip  = kHwStrips;         // 3
constexpr int kAuxStrip   = kHwStrips + 1;     // 4: voice chat, never to a stream or B bus
constexpr int kVaio3Strip = kHwStrips + 2;     // 5: a dedicated media player
constexpr int kPhysBuses  = 3;                 // A1 A2 A3
constexpr int kVirtBuses  = 2;                 // B1 B2
constexpr int kBuses      = kPhysBuses + kVirtBuses;
constexpr int kChan       = 2;
constexpr int kEqBands    = 12;
constexpr int kNameLen    = 192;
constexpr int kLabelLen   = 28;                // user-supplied strip/bus names
constexpr int kVbanStreams = 8;                // Banana offers 8 in and 8 out
constexpr int kCables      = 3;                // standalone virtual cables

// A hardware strip's routing string is either empty, a PipeWire source
// node.name, or "cable:N" naming one of the engine's own virtual cables.
constexpr const char* kCablePrefix = "cable:";

using af = std::atomic<float>;
using ai = std::atomic<int32_t>;
using au = std::atomic<uint32_t>;

// Filter shapes an EQ band can take. The names match the Equalizer APO /
// Peace / AutoEq vocabulary so an imported profile maps across one-to-one:
// PK, LSC/LS, HSC/HS, LPQ/LP, HPQ/HP, NO, BP.
enum EqFilterType : int32_t {
    kEqPeak = 0, kEqLowShelf, kEqHighShelf, kEqHighPass, kEqLowPass,
    kEqNotch, kEqBandPass, kEqTypeCount
};

// Bus modes. A bus sums its strips in stereo; the mode decides what comes out
// and how many channels that takes. engine/surround.h holds the layout and the
// matrix for each one, and asserts that its table still lines up with this list.
//
// This used to name the original's modes and implement none of them. Amix and
// Bmix are gone rather than reserved: they describe mixing one bus into another,
// which has no counterpart here, and a name with nothing behind it is worse than
// no name. UpMix61 became 5.1 and 7.1, which is what sound cards actually have.
enum BusMode : int32_t {
    kBusNormal = 0, kBusTvMix, kBusRepeat, kBusUpMix21, kBusUpMix41,
    kBusUpMix51, kBusUpMix71, kBusCenterOnly, kBusLfeOnly, kBusRearOnly,
    kBusModeCount
};

// A twelve-band parametric EQ. Buses have had one since v5; input strips gained
// the same block in v6, so one editor, one profile format and one engine chain
// serve both. `on` bypasses the whole block; `band_on` bypasses one band.
struct EqParams {
    ai  on;
    af  preamp_db;                // applied before the band chain
    af  gain[kEqBands];
    af  freq[kEqBands];
    af  q[kEqBands];
    ai  type[kEqBands];           // EqFilterType
    ai  band_on[kEqBands];
};

// Twelve bands spread over the audible range. Every band starts as a flat
// peaking filter, which the engine bypasses, so a fresh block sounds exactly
// like no EQ at all.
constexpr float kEqDefaultFreq[kEqBands] = {
    31, 62, 125, 250, 500, 1000, 2000, 4000, 6000, 8000, 12000, 16000
};

inline void eq_set_defaults(EqParams& p)
{
    p.on.store(0);
    p.preamp_db.store(0.0f);
    for (int k = 0; k < kEqBands; ++k) {
        p.gain[k].store(0.0f);
        p.freq[k].store(kEqDefaultFreq[k]);
        p.q[k].store(1.0f);
        p.type[k].store(kEqPeak);
        p.band_on[k].store(1);
    }
}

// A voice changer: a pitch shifter followed by a small rack of character
// effects, per input strip. Every field has an "off" value (0, or 1 for the
// decimation factor) so a default block is bit-transparent and the engine
// skips it entirely.
//
// Chain order is pitch -> drive -> ring -> crush -> chorus -> echo -> gain:
// the structural change first, then character, then space, so the echo
// repeats the finished voice rather than the raw one.
struct VoiceFx {
    ai  on;                       // whole-block bypass
    af  pitch;                    // semitones, -12 .. +12; 0 bypasses
    // Formants are what carry perceived body size. The pitch shifter is a
    // resampler, so it drags them along with it - which is why a big shift
    // sounds like a small person. Turn this on and they are controlled
    // separately: `formant` is the NET shift, whatever pitch is doing.
    ai  formant_on;
    af  formant;                  // semitones, -12 .. +12
    af  drive;                    // 0 .. 10 waveshaper amount
    af  ring_hz;                  // ring modulator, 0 = off
    af  ring_mix;                 // 0 .. 1
    ai  bits;                     // bit-crush depth, 0 = off, else 2 .. 15
    ai  downsample;               // sample-and-hold factor, 1 = off
    af  echo_ms;                  // 0 = off, else up to 1000
    af  echo_fb;                  // 0 .. 0.95
    af  echo_mix;                 // 0 .. 1
    af  chorus_ms;                // modulation depth, 0 = off
    af  chorus_hz;                // 0.05 .. 8
    af  chorus_mix;               // 0 .. 1
    af  reverb_size;              // 0 .. 1, small room to large hall
    af  reverb_damp;              // 0 .. 1, how fast the tail loses its highs
    af  reverb_mix;               // 0 = off
    // Pitch correction. The period tracker already measures the singer, so this
    // is a control loop over the pitch shifter rather than a new effect.
    ai  tune_on;
    af  tune_speed_ms;            // 0 snaps instantly - the hard-tune sound
    af  tune_amount;              // 0 .. 1, how much of the error to take out
    ai  tune_key;                 // pitch class of the tonic, 0 = C
    ai  tune_scale;               // TuneScale: chromatic, major, minor
    af  gain_db;                  // makeup, -24 .. +24
};

inline void fx_set_defaults(VoiceFx& p)
{
    p.on.store(0);
    p.pitch.store(0.0f);
    p.formant_on.store(0);
    p.formant.store(0.0f);
    p.drive.store(0.0f);
    p.ring_hz.store(0.0f);
    p.ring_mix.store(0.0f);
    p.bits.store(0);
    p.downsample.store(1);
    p.echo_ms.store(0.0f);
    p.echo_fb.store(0.0f);
    p.echo_mix.store(0.0f);
    p.chorus_ms.store(0.0f);
    p.chorus_hz.store(0.0f);
    p.chorus_mix.store(0.0f);
    p.reverb_size.store(0.5f);
    p.reverb_damp.store(0.5f);
    p.reverb_mix.store(0.0f);
    p.tune_on.store(0);
    p.tune_speed_ms.store(40.0f);
    p.tune_amount.store(1.0f);
    p.tune_key.store(0);
    p.tune_scale.store(0);
    p.gain_db.store(0.0f);
}

struct StripParams {
    ai  present;                  // strip has a live input attached
    ai  bus_on[kBuses];           // A1 A2 A3 B1 B2 assign buttons
    af  gain_db;                  // -60 .. +12
    ai  mute, solo, mono;
    af  gate, comp, audibility;   // 0 .. 10 knobs
    af  eq_low, eq_mid, eq_high;  // -12 .. +12 dB, the three fixed tone knobs
    af  pan_x, pan_y;             // -1 .. +1
    ai  mono_source;              // fold a mono capture across both channels
    af  limit_db;                 // output limiter ceiling
    // Time alignment, 0..500 ms. Applied at the very end of the strip, so every
    // bus it feeds gets the same delayed signal.
    af  delay_ms;
    ai  duck_key;                 // this strip's level drives the ducker
    af  duck_depth_db;            // how far this strip drops while ducking (<= 0)
    // Level sent to each PRE-FADER bus, in dB (kSendOffDb .. kSendMaxDb). A bus
    // with prefader set takes this strip at this level instead of through the
    // fader, so the fader can set what you hear while the send sets what, say,
    // a stream hears. Ignored for post-fader buses; bus_on still routes.
    af  send_db[kBuses];
    EqParams eq;                  // the parametric block, after the tone knobs
    VoiceFx  fx;                  // the voice changer, after the EQ
};

struct BusParams {
    af  gain_db;
    ai  mute, mono, sel;
    ai  mode;                     // BusMode
    // Time alignment, 0..500 ms, applied last of all. This is the one that
    // matters for listening: two output devices almost never have the same
    // latency (a Bluetooth headset can sit a quarter of a second behind a USB
    // interface), and only a delay on the BUS can line them up - a strip feeds
    // both, so delaying it moves both together.
    af  delay_ms;
    // Pre-fader bus: every strip arrives at its own send level (StripParams::
    // send_db), not through its fader. Off by default, so a bus behaves exactly
    // as it always has until someone asks for this.
    ai  prefader;
    // Auto-level: a slow loudness rider after the bus EQ, before the bus fader,
    // holding the bus near al_target LUFS within +al_max_boost / -al_max_cut dB.
    ai  al_on;
    af  al_target;
    af  al_max_boost, al_max_cut;
    EqParams eq;
};

// What a bus's auto-level is doing, for the meters.
enum AlState : int32_t {
    kAlOff = 0,          // disabled (gain is at, or ramping back to, 0 dB)
    kAlActive,           // tracking the target
    kAlHeldQuiet,        // too little material to judge: holding the gain
    kAlHeldDuck,         // the ducker is working: holding so as not to undo it
    kAlAtLimit,          // wants more than max boost / cut allows
};

struct Meters {
    af strip_pre [kStrips][kChan];   // pre-fader, post-input-gain
    af strip_post[kStrips][kChan];   // post-fader, what feeds the matrix
    af bus_out   [kBuses][kChan];
    af strip_gate_gain[kStrips];     // 1.0 = open
    af strip_comp_gr  [kStrips];     // dB of gain reduction (<= 0)
    af strip_duck_gr  [kStrips];     // dB removed by the ducker (<= 0)
    ai strip_clip     [kStrips];     // latched; cleared by the GUI
    ai bus_clip       [kBuses];
    af duck_env;                     // 0..1, how open the ducker currently is

    // Loudness, ITU-R BS.1770-4. Peak says whether it will clip; loudness says
    // how loud it will sound, which is what every streaming platform measures
    // and what a peak meter cannot tell you. Short-term is the rolling 3 s
    // window; integrated is gated and runs from the last reset.
    af bus_lufs_s [kBuses];
    af bus_lufs_i [kBuses];
    af bus_al_db   [kBuses];         // gain the auto-level is applying now
    ai bus_al_state[kBuses];         // AlState
};

// ---------------------------------------------------------------------------
// Screen-share stream. The engine owns the stream sink (kStreamSinkName) and
// keeps Discord's capture wired to the stream bus: one copy of the bus into
// the capture Discord made for it, callers' voices (AUX) never, and nothing
// else. Written by the engine only; the GUI and bb-ctl read it.
// ---------------------------------------------------------------------------
enum StreamSinkState : int32_t {
    kSinkAbsent = 0,     // none yet (or it was removed and is being recreated)
    kSinkCreating,       // asked PipeWire for it, waiting
    kSinkOwned,          // the engine's own
    kSinkExternal,       // someone else's node with that name (an old config file)
    kSinkFailed,         // creation failed; retrying with backoff
};

enum StreamGuardMode : int32_t {
    kGuardModeOff = 0,   // touch nothing
    kGuardModeEcho,      // only keep AUX-carrying buses out of Discord
    kGuardModeOn,        // the stream bus is Discord's only source (default)
};

enum StreamGuardState : int32_t {
    kGuardOff = 0,       // mode off
    kGuardIdle,          // nothing is capturing
    kGuardEchoOnly,      // capturing, but no stream bus is set up
    kGuardOwnCapture,    // fed into Discord's own capture of the stream bus
    kGuardFallback,      // Discord is not capturing the bus (a single window is
                         // shared): fed into every capture instead
    kGuardBusMissing,    // a stream bus is assigned but its node is not up
};

struct StreamStatus {
    ai  sink_state;               // StreamSinkState
    ai  bus;                      // stream bus index, -1 = none
    ai  guard_state;              // StreamGuardState
    ai  captures;                 // discord_capture nodes seen
    au  links_made;
    au  echo_dropped;             // AUX-carrying bus -> Discord, removed
    au  dup_dropped;              // anything else into Discord, removed
    au  relink_fights;            // the session manager kept putting a link back
};

// ---------------------------------------------------------------------------
// Spectrum analyser. One signal at a time: whichever EQ editor is open asks for
// its own, and nothing is measured while none is. Analysis runs on the engine's
// control thread, off the realtime path.
// ---------------------------------------------------------------------------
constexpr int kSpecBins = 64;
constexpr int kSpecNone = -1;

// Source encoding: buses occupy 0..kBuses-1, strips follow.
inline constexpr int spec_bus_src(int b)   { return b; }
inline constexpr int spec_strip_src(int i) { return kBuses + i; }
constexpr int kSpecSourceCount = kBuses + kStrips;

struct Spectrum {
    ai  source;                   // what a GUI wants measured; kSpecNone = idle
    ai  active;                   // what the engine is actually measuring
    au  seq;                      // bumped after every refresh
    af  f_lo, f_hi;               // frequency range the bins span
    af  bin_db[kSpecBins];        // dBFS, log-spaced, already peak-decayed
};

// Seqlock: writer bumps to odd, writes, bumps to even. Reader retries while
// odd or while the count changed underneath it.
struct Routing {
    au  seq;
    char hw_in  [kHwStrips][kNameLen];   // source node.name feeding strips 0..2
    char bus_out[kPhysBuses][kNameLen];  // sink node.name fed by A1..A3
    // Human-readable names for the same devices. Node names encode the USB port,
    // so they change when hardware is replugged; the description usually does
    // not, and lets the engine re-find a device whose node.name has moved.
    char hw_in_desc  [kHwStrips][kNameLen];
    char bus_out_desc[kPhysBuses][kNameLen];
    // Bumped by whoever asks for a route explicitly. An unchanged device name is
    // not proof the link is live: a stream naming a target that is not in the
    // graph yet gets handed to the default device instead, and the engine has no
    // way to notice from the name alone. Without these, re-issuing the very
    // route that is already recorded - the obvious way to repair a strip
    // pointing at the wrong source - was silently a no-op, and only routing to
    // "-" and back rebuilt the stream.
    uint32_t hw_in_gen  [kHwStrips];
    uint32_t bus_out_gen[kPhysBuses];
};

enum Command : int32_t {
    kCmdNone = 0, kCmdResetMeters, kCmdQuit,
    kCmdRecStart, kCmdRecStop, kCmdPlayStart, kCmdPlayStop, kCmdVbanReload,
    kCmdClearClip, kCmdResetLoudness
};

// Bounded ring of engine commands so rapid bursts (e.g. preset load + click)
// are never overwritten in a single slot. Multi-producer writes serialize
// under ShmWriteLock; the engine control loop consumes sequentially via `wr`.
struct CmdQueue {
    static constexpr uint32_t kCap = 16;
    au wr;
    ai slots[kCap];
};

// The timing-test click. Period is deliberately longer than Delay::kMaxMs: at
// 500 ms of alignment delay a shorter one would wrap, and two outputs half a
// period apart sound exactly like two outputs perfectly aligned.
constexpr float kClickPeriodMs = 700.0f;
constexpr int   kClickMaxSec   = 180;

enum RecState : int32_t { kRecIdle = 0, kRecRecording, kRecPlaying };

// The tape deck: records one bus to WAV, and plays a WAV back into the matrix
// through its own bus-assign row, the way Banana's recorder strip does.
struct Recorder {
    ai   state;                   // RecState
    ai   source_bus;              // bus captured while recording
    ai   bus_on[kBuses];          // where playback is routed
    af   gain_db;                 // playback gain
    ai   loop;
    au   frames_written;
    au   frames_played;
    au   total_frames;            // loaded file's length in ENGINE frames, 0 if
                                  // none - the same unit as frames_played, so
                                  // the two divide by one rate
    ai   err;                     // non-zero if the last operation failed
    au   cfg_seq;                 // seqlock guarding the two paths below
    char rec_path[kNameLen];
    char play_path[kNameLen];
};

// VBAN stream configuration. Strings live behind vban.seq, and the engine
// applies changes from its (non-realtime) control timer by loading and
// unloading the corresponding PipeWire modules.
struct VbanOutCfg {
    int32_t enabled;
    int32_t source_bus;           // which bus is transmitted
    int32_t port;
    int32_t channels;
    int32_t rate;
    char    name[32];             // VBAN stream name
    char    host[64];             // destination IP
};

struct VbanInCfg {
    int32_t enabled;
    int32_t port;
    int32_t channels;
    int32_t rate;
    char    name[32];
};

// Custom names for strips and buses. Empty means "use the built-in name".
// Guarded by a seqlock because these are strings.
struct Labels {
    au   seq;
    char strip[kStrips][kLabelLen];
    char bus  [kBuses][kLabelLen];
};

struct VbanConfig {
    au         seq;
    VbanOutCfg out[kVbanStreams];
    VbanInCfg  in [kVbanStreams];
};

struct Shared {
    au  magic, version;
    au  struct_size;              // sizeof(Shared); guards against layout drift
    ai  engine_pid;
    af  samplerate;
    au  quantum;
    // How much of its realtime deadline the mixer is actually using, in tenths
    // of a percent, as a decaying peak. This used to be an `xruns` counter that
    // nothing ever incremented - a gauge permanently reading zero is worse than
    // no gauge, and now that a strip can switch on an FFT this is the number
    // that says whether there is room for it.
    au  dsp_load;
    au  engine_heartbeat;         // engine bumps every graph cycle

    // What PipeWire reports for each assigned device, in milliseconds: the
    // whole chain from this node to the speaker (or from the microphone to
    // this node). Read rather than measured - the graph already knows, and for
    // a Bluetooth sink it is the codec and link delay that nothing else can
    // see. This is what "align the outputs" divides up. -1 = not known yet.
    af  in_latency_ms [kHwStrips];
    af  out_latency_ms[kPhysBuses];

    // The timing test click. Bit b plays a tick on physical bus b, every
    // kClickPeriodMs, until the bit is cleared - injected after the bus fader
    // and the limiter but BEFORE the alignment delay, so it travels exactly
    // the path being measured and a bus you have turned down still ticks.
    //
    // A train rather than a one-shot, because the useful test is not "did it
    // click" but "is it one click or two": two outputs a quarter of a second
    // apart flam, and you can hear the flam close up as you turn the delay.
    // The engine clears this itself after kClickMaxSec, so a GUI that dies
    // mid-test cannot leave a tick running in someone's headphones.
    ai  click_mask;

    StripParams strip[kStrips];
    BusParams   bus[kBuses];
    Meters      meters;
    Spectrum    spec;
    Routing     routing;
    Recorder    rec;
    VbanConfig  vban;
    Labels      labels;

    // Sidechain ducker: strips flagged duck_key pull down every strip that has
    // a duck_depth, so music gets out of the way while you talk.
    af  duck_threshold_db;        // trigger level
    af  duck_attack_ms;
    af  duck_release_ms;
    ai  duck_enabled;

    // StreamGuardMode; a setting, saved in presets.
    ai  stream_guard_mode;
    StreamStatus stream;

    CmdQueue cmds;
};

// Returns nullptr-safe compatibility check for a mapped segment.
inline bool shm_compatible(const Shared* s)
{
    return s && s->magic.load() == kMagic
             && s->version.load() == kVersion
             && s->struct_size.load() == (uint32_t)sizeof(Shared);
}

inline void seqlock_write_begin(au& seq)
{
    uint32_t s = seq.load(std::memory_order_relaxed);
    if (s & 1u) ++s; // heal a writer killed mid-update under ShmWriteLock
    seq.store(s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
}

inline void seqlock_write_end(au& seq)
{
    const uint32_t s = seq.load(std::memory_order_relaxed);
    seq.store((s & 1u) ? (s + 1) : (s + 2), std::memory_order_release);
}

// Reads the custom labels; returns false if the caller should retry.
inline bool labels_read(const Labels& l, char strip[kStrips][kLabelLen],
                        char bus[kBuses][kLabelLen])
{
    const uint32_t s0 = l.seq.load(std::memory_order_acquire);
    if (s0 & 1u) return false;
    std::memcpy(strip, l.strip, sizeof(char) * kStrips * kLabelLen);
    std::memcpy(bus,   l.bus,   sizeof(char) * kBuses  * kLabelLen);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (l.seq.load(std::memory_order_relaxed) != s0) return false;
    for (int i = 0; i < kStrips; ++i) strip[i][kLabelLen - 1] = 0;
    for (int b = 0; b < kBuses;  ++b) bus  [b][kLabelLen - 1] = 0;
    return true;
}

inline void routing_write_begin(Routing& r) { seqlock_write_begin(r.seq); }
inline void routing_write_end  (Routing& r) { seqlock_write_end(r.seq); }

// Returns false if the caller should retry.
inline bool routing_read(const Routing& r, uint32_t& seen,
                         char hw[kHwStrips][kNameLen],
                         char out[kPhysBuses][kNameLen],
                         char hwd[kHwStrips][kNameLen] = nullptr,
                         char outd[kPhysBuses][kNameLen] = nullptr,
                         uint32_t hwg[kHwStrips] = nullptr,
                         uint32_t outg[kPhysBuses] = nullptr)
{
    const uint32_t s0 = r.seq.load(std::memory_order_acquire);
    if (s0 & 1u) return false;
    std::memcpy(hw,  r.hw_in,   sizeof(char) * kHwStrips  * kNameLen);
    std::memcpy(out, r.bus_out, sizeof(char) * kPhysBuses * kNameLen);
    if (hwd)  std::memcpy(hwd,  r.hw_in_desc,   sizeof(char) * kHwStrips  * kNameLen);
    if (outd) std::memcpy(outd, r.bus_out_desc, sizeof(char) * kPhysBuses * kNameLen);
    if (hwg)  std::memcpy(hwg,  r.hw_in_gen,    sizeof(uint32_t) * kHwStrips);
    if (outg) std::memcpy(outg, r.bus_out_gen,  sizeof(uint32_t) * kPhysBuses);
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint32_t s1 = r.seq.load(std::memory_order_relaxed);
    if (s0 != s1) return false;
    for (int i = 0; i < kHwStrips;  ++i) { hw[i][kNameLen - 1] = 0; if (hwd) hwd[i][kNameLen - 1] = 0; }
    for (int b = 0; b < kPhysBuses; ++b) { out[b][kNameLen - 1] = 0; if (outd) outd[b][kNameLen - 1] = 0; }
    seen = s1;
    return true;
}

inline bool vban_read(const VbanConfig& v, VbanOutCfg out[kVbanStreams],
                      VbanInCfg in[kVbanStreams], uint32_t* seen_out = nullptr)
{
    const uint32_t s0 = v.seq.load(std::memory_order_acquire);
    if (s0 & 1u) return false;
    std::memcpy(out, v.out, sizeof(VbanOutCfg) * kVbanStreams);
    std::memcpy(in,  v.in,  sizeof(VbanInCfg)  * kVbanStreams);
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint32_t s1 = v.seq.load(std::memory_order_relaxed);
    if (s0 != s1) return false;
    for (int i = 0; i < kVbanStreams; ++i) {
        out[i].name[sizeof(out[i].name) - 1] = 0;
        out[i].host[sizeof(out[i].host) - 1] = 0;
        in[i].name[sizeof(in[i].name) - 1]   = 0;
    }
    if (seen_out) *seen_out = s1;
    return true;
}

inline bool rec_paths_read(const Recorder& r, char rec_out[kNameLen], char play_out[kNameLen])
{
    const uint32_t s0 = r.cfg_seq.load(std::memory_order_acquire);
    if (s0 & 1u) return false;
    std::memcpy(rec_out,  r.rec_path,  kNameLen);
    std::memcpy(play_out, r.play_path, kNameLen);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (r.cfg_seq.load(std::memory_order_relaxed) != s0) return false;
    rec_out[kNameLen - 1]  = 0;
    play_out[kNameLen - 1] = 0;
    return true;
}

inline void send_cmd(Shared* s, Command c)
{
    if (!s || c == kCmdNone) return;
    ShmWriteLock lk;
    const uint32_t w = s->cmds.wr.load(std::memory_order_relaxed);
    s->cmds.slots[w % CmdQueue::kCap].store((int32_t)c, std::memory_order_relaxed);
    s->cmds.wr.store(w + 1, std::memory_order_release);
}

// A strip's mix settings as a fresh engine starts them. Hardware strips
// default to A1; VAIO and AUX to A1 + B1, which is the layout most people end
// up building by hand anyway. VAIO3 carries a music player, and music on a B
// bus is music in somebody's microphone, so it starts on A1 alone.
inline void strip_set_defaults(StripParams& p, int index)
{
    for (int b = 0; b < kBuses; ++b) p.bus_on[b].store(0);
    p.bus_on[0].store(1);
    if (index >= kHwStrips && index != kVaio3Strip) p.bus_on[kPhysBuses].store(1);
    p.gain_db.store(0.0f);
    p.mute.store(0); p.solo.store(0); p.mono.store(0);
    p.gate.store(0.0f); p.comp.store(0.0f); p.audibility.store(0.0f);
    p.eq_low.store(0.0f); p.eq_mid.store(0.0f); p.eq_high.store(0.0f);
    p.pan_x.store(0.0f); p.pan_y.store(0.0f);
    p.mono_source.store(0);
    p.limit_db.store(12.0f);
    p.delay_ms.store(0.0f);
    p.duck_key.store(0);
    p.duck_depth_db.store(0.0f);
    for (int b = 0; b < kBuses; ++b) p.send_db[b].store(0.0f);
    eq_set_defaults(p.eq);
    fx_set_defaults(p.fx);
}

inline void set_defaults(Shared* s)
{
    s->magic.store(kMagic);
    s->version.store(kVersion);
    s->struct_size.store((uint32_t)sizeof(Shared));
    s->samplerate.store(48000.0f);
    s->quantum.store(1024);
    s->dsp_load.store(0);
    for (int i = 0; i < kHwStrips;  ++i) s->in_latency_ms[i].store(-1.0f);
    for (int b = 0; b < kPhysBuses; ++b) s->out_latency_ms[b].store(-1.0f);
    s->click_mask.store(0);
    for (int b = 0; b < kBuses; ++b) {
        s->meters.bus_lufs_s[b].store(-70.0f);
        s->meters.bus_lufs_i[b].store(-70.0f);
    }

    for (int i = 0; i < kStrips; ++i) {
        s->strip[i].present.store(0);
        strip_set_defaults(s->strip[i], i);
    }
    for (int b = 0; b < kBuses; ++b) {
        BusParams& p = s->bus[b];
        p.gain_db.store(0.0f);
        p.mute.store(0); p.mono.store(0); p.sel.store(b == 0 ? 1 : 0);
        p.mode.store(kBusNormal);
        p.delay_ms.store(0.0f);
        p.prefader.store(0);
        p.al_on.store(0);
        p.al_target.store(kAlDefaultTarget);
        p.al_max_boost.store(kAlDefaultBoost);
        p.al_max_cut.store(kAlDefaultCut);
        eq_set_defaults(p.eq);
        s->meters.bus_al_db[b].store(0.0f);
        s->meters.bus_al_state[b].store(kAlOff);
    }
    routing_write_begin(s->routing);
    std::memset(s->routing.hw_in, 0, sizeof(s->routing.hw_in));
    std::memset(s->routing.bus_out, 0, sizeof(s->routing.bus_out));
    std::memset(s->routing.hw_in_desc, 0, sizeof(s->routing.hw_in_desc));
    std::memset(s->routing.bus_out_desc, 0, sizeof(s->routing.bus_out_desc));
    std::memset(s->routing.hw_in_gen, 0, sizeof(s->routing.hw_in_gen));
    std::memset(s->routing.bus_out_gen, 0, sizeof(s->routing.bus_out_gen));
    routing_write_end(s->routing);

    s->spec.source.store(kSpecNone);
    s->spec.active.store(kSpecNone);
    s->spec.seq.store(0);
    s->spec.f_lo.store(20.0f);
    s->spec.f_hi.store(20000.0f);
    for (int k = 0; k < kSpecBins; ++k) s->spec.bin_db[k].store(-120.0f);

    s->rec.state.store(kRecIdle);
    s->rec.source_bus.store(0);
    for (int b = 0; b < kBuses; ++b) s->rec.bus_on[b].store(b == 0 ? 1 : 0);
    s->rec.gain_db.store(0.0f);
    s->rec.loop.store(0);
    s->rec.frames_written.store(0);
    s->rec.frames_played.store(0);
    s->rec.total_frames.store(0);
    s->rec.err.store(0);
    s->rec.cfg_seq.store(0);
    std::memset(s->rec.rec_path, 0, sizeof(s->rec.rec_path));
    std::memset(s->rec.play_path, 0, sizeof(s->rec.play_path));

    s->duck_enabled.store(0);
    s->duck_threshold_db.store(-34.0f);
    s->duck_attack_ms.store(12.0f);
    s->duck_release_ms.store(320.0f);
    for (int i = 0; i < kStrips; ++i) {
        s->meters.strip_duck_gr[i].store(0.0f);
        s->meters.strip_clip[i].store(0);
    }
    for (int b = 0; b < kBuses; ++b) s->meters.bus_clip[b].store(0);
    s->meters.duck_env.store(0.0f);

    s->labels.seq.store(0);
    std::memset(s->labels.strip, 0, sizeof(s->labels.strip));
    std::memset(s->labels.bus,   0, sizeof(s->labels.bus));

    s->vban.seq.store(0);
    for (int i = 0; i < kVbanStreams; ++i) {
        VbanOutCfg& o = s->vban.out[i];
        o.enabled = 0; o.source_bus = kPhysBuses; o.port = 6980 + i;
        o.channels = 2; o.rate = 48000;
        std::snprintf(o.name, sizeof(o.name), "Stream%d", i + 1);
        o.host[0] = 0;
        VbanInCfg& n = s->vban.in[i];
        n.enabled = 0; n.port = 6980 + i; n.channels = 2; n.rate = 48000;
        std::snprintf(n.name, sizeof(n.name), "Stream%d", i + 1);
    }
    s->stream_guard_mode.store(kGuardModeOn);
    s->stream.sink_state.store(kSinkAbsent);
    s->stream.bus.store(-1);
    s->stream.guard_state.store(kGuardIdle);
    s->stream.captures.store(0);
    s->stream.links_made.store(0);
    s->stream.echo_dropped.store(0);
    s->stream.dup_dropped.store(0);
    s->stream.relink_fights.store(0);

    s->cmds.wr.store(0);
    for (uint32_t i = 0; i < CmdQueue::kCap; ++i) s->cmds.slots[i].store(kCmdNone);
}

} // namespace bb
