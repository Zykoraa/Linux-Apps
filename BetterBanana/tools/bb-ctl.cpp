// bb-ctl - command line control for the betterbanana engine.
// Maps the same shared-memory segment the GUI uses.
#include "../common/protocol.h"
#include "../common/preset.h"
#include "../common/streamsetup.h"
#include "../engine/surround.h"
#include "../engine/delay.h"
#include "../common/eqprofile.h"
#include "../common/fxpreset.h"
#include "../engine/autotune.h"
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>
#include <algorithm>
#include <sys/stat.h>
#include <dirent.h>
#include <csignal>

using namespace bb;

// clampf comes from dsp.h via eqprofile.h; only the integer form is local.
static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Header layout (magic, version, struct_size, engine_pid) is stable across
// versions, so "quit" can find and signal the engine even when the rest of the
// struct has changed underneath us.
static pid_t engine_pid_unchecked()
{
    int fd = shm_open(shm_name(), O_RDONLY, 0600);
    if (fd < 0) return -1;
    if (!shm_validate_fd(fd, offsetof(Shared, samplerate))) { close(fd); return -1; }
    void* m = mmap(nullptr, sizeof(Shared), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return -1;
    const Shared* s = static_cast<const Shared*>(m);
    pid_t pid = (s->magic.load() == kMagic) ? (pid_t)s->engine_pid.load() : -1;
    munmap(m, sizeof(Shared));
    return pid;
}

static Shared* map_shm(bool rw = true)
{
    int fd = shm_open(shm_name(), rw ? O_RDWR : O_RDONLY, 0600);
    if (fd < 0) { std::fprintf(stderr, "bb-ctl: engine not running (%s)\n", shm_name()); return nullptr; }
    if (!shm_validate_fd(fd, sizeof(Shared))) {
        std::fprintf(stderr, "bb-ctl: invalid or unsafe shm (%s)\n", shm_name());
        close(fd);
        return nullptr;
    }
    void* m = mmap(nullptr, sizeof(Shared), PROT_READ | (rw ? PROT_WRITE : 0), MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) { perror("mmap"); return nullptr; }
    Shared* s = static_cast<Shared*>(m);
    if (!shm_compatible(s)) {
        std::fprintf(stderr, "bb-ctl: engine/tool version mismatch "
                             "(engine v%u/%uB, tool v%u/%zuB). Rebuild both and restart the engine.\n",
                     s->version.load(), s->struct_size.load(), kVersion, sizeof(Shared));
        munmap(m, sizeof(Shared));
        return nullptr;
    }
    return s;
}

static float db(float lin) { return lin <= 1e-7f ? -99.9f : 20.0f * std::log10(lin); }

static void bar(float lin)
{
    const float d = db(lin);
    int n = (int)((d + 60.0f) / 60.0f * 24.0f);
    if (n < 0) n = 0;
    if (n > 24) n = 24;
    std::printf("[");
    for (int i = 0; i < 24; ++i) std::putchar(i < n ? '#' : '.');
    std::printf("] %6.1f dB", d);
}

static const char* kStripName[kStrips] = { "HW IN 1", "HW IN 2", "HW IN 3", "VAIO", "AUX", "VAIO3" };
static const char* kBusName[kBuses]    = { "A1", "A2", "A3", "B1", "B2" };

// "  16.0 ms" or "       -", the same width either way, so a column of them
// still reads as a column when a device has not reported.
static void fmt_ms(char* out, size_t n, float ms)
{
    if (ms < 0.0f) std::snprintf(out, n, "%9s", "-");
    else           std::snprintf(out, n, "%6.1f ms", ms);
}

static void usage()
{
    std::printf(
      "bb-ctl - control the betterbanana engine\n\n"
      "  status                      show routing, gains and device assignment\n"
      "  meters [n]                  print meters n times (default 1, ~10/s)\n"
      "  strip <i> gain <dB>         -60 .. +12\n"
      "  strip <i> mute|solo|mono <0|1|toggle>\n"
      "  strip <i> key <0|1>         this strip triggers the ducker\n"
      "  strip <i> duck <dB>         how far this strip drops while ducking\n"
      "  strip <i> gate|comp|aud <0..10>\n"
      "  strip <i> eq <low> <mid> <high>   dB, -12 .. +12 (the three tone knobs)\n"
      "  strip <i> eqon <0|1>        the strip's parametric EQ\n"
      "  strip <i> preamp <dB>       parametric preamp, -24 .. +12\n"
      "  strip <i> band <0..11> <gain> <freq> <Q> [type] [on]\n"
      "  strip <i> pan <-1..1>\n"
      "  strip <i> fx on|off|show\n"
      "  strip <i> fx preset <name>       voice changer preset (bb-ctl fx list)\n"
      "  strip <i> fx pitch <semitones>   -12 .. +12, 0 is off\n"
      "  strip <i> fx formant <st>|off    move formants independently of pitch\n"
      "  strip <i> fx drive <0..10> | gain <dB>\n"
      "  strip <i> fx ring <Hz> <mix>     ring modulator, 0 Hz is off\n"
      "  strip <i> fx crush <bits> <n>    bit depth (0 off), sample-hold (1 off)\n"
      "  strip <i> fx echo <ms> <fb> <mix>\n"
      "  strip <i> fx chorus <ms> <Hz> <mix>\n"
      "  strip <i> fx reverb <size> <damp> <mix>   all 0..1, mix 0 is off\n"
      "  strip <i> fx tune off | <speed_ms> [amount]   pitch correction, 0 ms snaps\n"
      "  strip <i> fx key <C..B> | scale <chromatic|major|minor>\n"
      "  strip <i> bus <A1|A2|A3|B1|B2> <0|1>\n"
      "  strip <i> send [bus] <dB>   level into a pre-fader bus, -60 (off) .. +12;\n"
      "                              without a bus, the stream bus\n"
      "  bus <b> prefader <0|1> [--keep-sends]\n"
      "                              take strips at their send level instead of\n"
      "                              through their faders; sends start at the faders\n"
      "  stream [status]             the screen-share stream, as key/value lines\n"
      "  stream setup [A1|A2|A3] [--bus-only] [--autolevel] [--dry-run]\n"
      "                              set up the stream bus in one step\n"
      "  stream guard off|echo|on    what the engine lets into Discord's capture:\n"
      "                              nothing changed / callers kept out / stream bus only\n"
      "  bus <b> autolevel on|off | target <LUFS> | boost <dB> | cut <dB>\n"
      "                              ride the bus to a steady loudness (default -16)\n"
      "  bus <b> gain <dB> | mute <0|1> | mono <0|1> | eq <0|1>\n"
      "  strip <i> delay <ms>        hold this strip back, 0 .. 500\n"
      "  bus <b> delay <ms>          hold this bus back, 0 .. 500\n"
      "  bus align                   delay every output to meet the slowest\n"
      "  bus align clear             take it back: every output straight through\n"
      "  timing                      the whole alignment picture, in words\n"
      "  click on [A1 A2 A3] | off   tick the outputs so you can hear the timing\n"
      "  loudness reset              start the integrated measurement again\n"
      "  bus <b> mode <name|n>       A1..A3 only: Normal, TV mix, Repeat,\n"
      "                              Up-mix 2.1/4.1/5.1/7.1, Centre only,\n"
      "                              Subwoofer only, Rears only\n"
      "  bus <b> preamp <dB>         EQ preamp, -24 .. +12\n"
      "  bus <b> band <0..11> <gain> <freq> <Q> [type] [on]\n"
      "                              type: pk ls hs hp lp notch bp\n"
      "  fx list                     list voice changer presets\n"
      "  eq list                     list built-in and saved EQ profiles\n"
      "  eq show <t>                 print an EQ as Equalizer APO text\n"
      "  eq load <t> <name|file>     apply a built-in, saved or APO/AutoEq file\n"
      "  eq save <t> <name>          save an EQ as a named profile\n"
      "  eq flat <t>                 reset an EQ to flat\n"
      "  eq preamp <t>               set the preamp so the curve cannot clip\n"
      "     <t> is a bus (A1..B2) or an input strip (s0..s5)\n"
      "  route in <1..3> <source-node-name|cable:0..2|->\n"
      "  route out <A1|A2|A3> <sink-node-name|->\n"
      "  rec file <path> | bus <A1..B2> | start | stop\n"
      "  play file <path> | start | stop | gain <dB> | loop <0|1>\n"
      "  play bus <A1|A2|A3|B1|B2> <0|1>\n"
      "  vban out <1..8> on|off | host <ip> | port <n> | name <s> | bus <A1..B2>\n"
      "  vban in  <1..8> on|off | port <n> | name <s>\n"
      "  vban apply                  reload VBAN modules\n"
      "  label strip <0..5> <name>   rename a strip (empty resets)\n"
      "  label bus <A1..B2> <name>   rename a bus\n"
      "  preset save <name|path>     save current state\n"
      "  preset load <name|path>     restore a saved state\n"
      "  preset list                 list saved presets\n"
      "  preset startup              show which preset loads when the engine starts\n"
      "  preset startup <name|none>  set it\n"
      "  duck on|off|toggle | threshold <dB> | attack <ms> | release <ms>\n"
      "  clearclip                   clear latched clip indicators\n"
      "  autostart                   show what starts at login\n"
      "  autostart engine|gui on|off set what starts at login\n"
      "  reset                       reset meters\n"
      "  quit                        stop the engine\n\n"
      "  strip index: 0=HW1 1=HW2 2=HW3 3=VAIO 4=AUX\n");
}

// Matches a mode name the way someone would type it: case, spaces, hyphens and
// dots all ignored, and the British spelling of "centre" folded onto the other
// one so both work.
static std::string squash(const std::string& in)
{
    std::string o;
    for (char c : in)
        if (std::isalnum((unsigned char)c)) o += (char)std::tolower((unsigned char)c);
    const std::string from = "centre", to = "center";
    for (size_t at = o.find(from); at != std::string::npos; at = o.find(from, at + to.size()))
        o.replace(at, from.size(), to);
    return o;
}

static int bus_index(const char* s)
{
    for (int b = 0; b < kBuses; ++b) if (strcasecmp(s, kBusName[b]) == 0) return b;
    if (s[0] >= '0' && s[0] <= '4' && s[1] == 0) return s[0] - '0';
    return -1;
}

// The bus whose output is the screen-share sink, or -1. The engine publishes
// it once it is running the stream guard; until then, work it out from the
// routing exactly as it does.
static int stream_bus(Shared* s)
{
    const int pub = s->stream.bus.load();
    if (pub >= 0 && pub < kPhysBuses) return pub;
    char hw[kHwStrips][kNameLen], bo[kPhysBuses][kNameLen];
    uint32_t seq = 0;
    bool ok = false;
    for (int t = 0; t < 16 && !ok; ++t) ok = routing_read(s->routing, seq, hw, bo);
    if (!ok) return -1;
    for (int b = 0; b < kPhysBuses; ++b)
        if (std::strcmp(bo[b], kStreamSinkName) == 0) return b;
    return -1;
}

// The voice changer, as "strip <i> fx <what> [values...]" from argv[4].
static bool set_fx(VoiceFx& p, int argc, char** argv)
{
    const std::string w = argv[4];
    auto need = [&](int n) {
        if (argc >= 5 + n) return true;
        std::fprintf(stderr, "fx %s needs %d value%s\n", w.c_str(), n, n == 1 ? "" : "s");
        return false;
    };
    FxValues v = fx_capture(p);
    if      (w == "on")  { p.on.store(1); return true; }
    else if (w == "off") { p.on.store(0); return true; }
    else if (w == "show") {
        const int idx = fx_preset_index(v);
        std::printf("on %d  preset %s\n  pitch %.2f st  formant %s  drive %.2f  gain %.2f dB\n"
                    "  ring %.1f Hz mix %.2f\n  crush %d bits, downsample %d\n"
                    "  echo %.0f ms fb %.2f mix %.2f\n  chorus %.2f ms %.2f Hz mix %.2f\n"
                    "  reverb size %.2f damp %.2f mix %.2f\n"
                    "  tune %s  speed %.0f ms  amount %.0f%%  key %s  scale %s\n",
                    p.on.load(), idx >= 0 ? fx_presets()[idx].name : "(custom)",
                    v.pitch,
                    v.formant_on ? (std::to_string(v.formant) + " st").c_str()
                                 : "follows pitch",
                    v.drive, v.gain_db, v.ring_hz, v.ring_mix,
                    v.bits, v.downsample, v.echo_ms, v.echo_fb, v.echo_mix,
                    v.chorus_ms, v.chorus_hz, v.chorus_mix,
                    v.reverb_size, v.reverb_damp, v.reverb_mix,
                    v.tune_on ? "ON " : "off", v.tune_speed_ms, 100.0f * v.tune_amount,
                    tune_note_name(v.tune_key),
                    v.tune_scale == kTuneMajor ? "major"
                      : (v.tune_scale == kTuneMinor ? "minor" : "chromatic"));
        return true;
    }
    else if (w == "preset") {
        if (!need(1)) return false;
        if (!fx_preset_by_name(argv[5], v)) {
            std::fprintf(stderr, "bb-ctl: no voice preset '%s' (try: bb-ctl fx list)\n", argv[5]);
            return false;
        }
        fx_apply(p, v);
        // "Off" is how you clear it, so it should not also switch the block on.
        p.on.store(std::string(argv[5]) == "Off" ? 0 : 1);
        return true;
    }
    else if (w == "pitch")  { if (!need(1)) return false; v.pitch = atof(argv[5]); }
    else if (w == "formant") {
        if (!need(1)) return false;
        if (std::string(argv[5]) == "off") { v.formant_on = false; v.formant = 0.0f; }
        else { v.formant_on = true; v.formant = atof(argv[5]); }
    }
    else if (w == "drive")  { if (!need(1)) return false; v.drive = atof(argv[5]); }
    else if (w == "gain")   { if (!need(1)) return false; v.gain_db = atof(argv[5]); }
    else if (w == "ring")   { if (!need(2)) return false; v.ring_hz = atof(argv[5]); v.ring_mix = atof(argv[6]); }
    else if (w == "crush")  { if (!need(2)) return false; v.bits = atoi(argv[5]); v.downsample = atoi(argv[6]); }
    else if (w == "echo")   { if (!need(3)) return false; v.echo_ms = atof(argv[5]); v.echo_fb = atof(argv[6]); v.echo_mix = atof(argv[7]); }
    else if (w == "chorus") { if (!need(3)) return false; v.chorus_ms = atof(argv[5]); v.chorus_hz = atof(argv[6]); v.chorus_mix = atof(argv[7]); }
    else if (w == "reverb") { if (!need(3)) return false; v.reverb_size = atof(argv[5]); v.reverb_damp = atof(argv[6]); v.reverb_mix = atof(argv[7]); }
    else if (w == "tune") {
        if (!need(1)) return false;
        const std::string a = argv[5];
        if (a == "off") v.tune_on = false;
        else if (a == "on") v.tune_on = true;
        else {
            v.tune_on = true;
            v.tune_speed_ms = atof(argv[5]);
            if (argc >= 7) v.tune_amount = atof(argv[6]);
        }
    }
    else if (w == "key") {
        if (!need(1)) return false;
        static const char* kNames[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
        int k = -1;
        for (int i = 0; i < 12; ++i) if (strcasecmp(argv[5], kNames[i]) == 0) k = i;
        if (k < 0) { k = atoi(argv[5]); if (k < 0 || k > 11) { std::fprintf(stderr, "key: C..B or 0..11\n"); return false; } }
        v.tune_key = k;
    }
    else if (w == "scale") {
        if (!need(1)) return false;
        const std::string a = argv[5];
        if      (a == "chromatic") v.tune_scale = kTuneChromatic;
        else if (a == "major")     v.tune_scale = kTuneMajor;
        else if (a == "minor")     v.tune_scale = kTuneMinor;
        else { std::fprintf(stderr, "scale: chromatic, major or minor\n"); return false; }
    }
    else { usage(); return false; }
    fx_apply(p, v);
    return true;
}

// "<band> <gain> <freq> <Q> [type] [on]" starting at argv[4]; shared by the
// strip and bus forms so they cannot drift apart.
static bool set_band(EqParams& p, int argc, char** argv)
{
    const int k = atoi(argv[4]);
    if (k < 0 || k >= kEqBands) {
        std::fprintf(stderr, "band must be 0..%d\n", kEqBands - 1);
        return false;
    }
    p.gain[k].store(clampf(atof(argv[5]), -24.0f, 24.0f));
    p.freq[k].store(clampf(atof(argv[6]), 10.0f, 24000.0f));
    p.q[k].store(clampf(atof(argv[7]), 0.1f, 20.0f));
    if (argc >= 9) {
        const int t = eq_type_from_tag(argv[8]);
        if (t < 0) { std::fprintf(stderr, "type: pk ls hs hp lp notch bp\n"); return false; }
        p.type[k].store(t);
    }
    if (argc >= 10) p.band_on[k].store(atoi(argv[9]) ? 1 : 0);
    return true;
}

// An EQ block belongs to a bus (A1..B2) or to an input strip (s0..s4). Both
// are the same struct, so every eq subcommand works on either.
static EqParams* eq_target(Shared* s, const char* name, std::string& label)
{
    const int b = bus_index(name);
    if (b >= 0) { label = kBusName[b]; return &s->bus[b].eq; }
    if ((name[0] == 's' || name[0] == 'S') && name[1] >= '0' && name[1] <= '9' && name[2] == 0) {
        const int i = name[1] - '0';
        if (i < kStrips) { label = kStripName[i]; return &s->strip[i].eq; }
    }
    return nullptr;
}

static bool vban_str_safe(const char* s, bool host_only)
{
    if (!s) return false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        const unsigned char c = *p;
        if (c < 0x20 || c == 0x7f) return false;
        if (host_only) {
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == ':' || c == '-'))
                return false;
        } else {
            if (c == '"' || c == '\\' || c == '{' || c == '}' || c == '[' || c == ']')
                return false;
        }
    }
    return true;
}

int main(int argc, char** argv)
{
    if (argc < 2) { usage(); return 1; }

    // Start-at-login needs no running engine, so handle it before mapping.
    if (std::string(argv[1]) == "autostart") {
        const std::string home = getenv("HOME") ? getenv("HOME") : ".";
        const std::string gui_desktop = home + "/.config/autostart/betterbanana.desktop";
        auto unit_state = [] {
            FILE* f = popen("systemctl --user is-enabled betterbanana-engine.service 2>/dev/null", "r");
            if (!f) return std::string("unknown");
            char buf[64] = {};
            if (!fgets(buf, sizeof(buf), f)) { pclose(f); return std::string("not-found"); }
            pclose(f);
            std::string v(buf);
            while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.pop_back();
            return v.empty() ? std::string("not-found") : v;
        };
        if (argc == 2) {
            std::printf("engine  %s\n", unit_state().c_str());
            std::printf("gui     %s\n",
                access(gui_desktop.c_str(), F_OK) == 0 ? "enabled" : "disabled");
            return 0;
        }
        if (argc < 4) { usage(); return 1; }
        const std::string what = argv[2], val = argv[3];
        const bool on = (val == "on" || val == "1" || val == "true");
        if (what == "engine") {
            std::string cmd = "systemctl --user ";
            cmd += on ? "enable" : "disable";
            cmd += " betterbanana-engine.service";
            if (std::system(cmd.c_str()) != 0) {
                std::fprintf(stderr, "bb-ctl: could not %s the service; is it installed?\n",
                             on ? "enable" : "disable");
                return 1;
            }
        } else if (what == "gui") {
            if (on) {
                std::string dir = home + "/.config/autostart";
                mkdir((home + "/.config").c_str(), 0755);
                mkdir(dir.c_str(), 0755);
                FILE* f = fopen(gui_desktop.c_str(), "w");
                if (!f) { perror("bb-ctl"); return 1; }
                fputs("[Desktop Entry]\nType=Application\nName=BetterBanana\n"
                      "Comment=Virtual audio mixer\nExec=bb-gui\nIcon=betterbanana\n"
                      "Terminal=false\nX-GNOME-Autostart-enabled=true\n", f);
                fclose(f);
            } else {
                unlink(gui_desktop.c_str());
            }
        } else { usage(); return 1; }
        std::printf("%s autostart %s\n", what.c_str(), on ? "enabled" : "disabled");
        return 0;
    }

    // Catalogues read nothing but built-ins and the profile directory, so they
    // answer whether or not an engine is running - which is exactly when you
    // want to look one up.
    if (std::string(argv[1]) == "fx" && argc >= 3 && std::string(argv[2]) == "list") {
        std::printf("voice changer presets:\n");
        const char* seen = "";
        for (const FxPreset& f : fx_presets()) {
            if (std::strcmp(seen, f.group) != 0) {
                std::printf("\n  %s\n", f.group);
                seen = f.group;
            }
            std::printf("    %s\n", f.name);
        }
        std::printf("\nApply one with:  bb-ctl strip <i> fx preset \"<name>\"\n"
                    "A telephone, radio, megaphone or walkie-talkie voice is EQ, "
                    "not an effect:\n"
                    "  bb-ctl eq load s0 Telephone    (also Radio, Megaphone, Walkie-Talkie)\n"
                    "  bb-ctl strip 0 eqon 1\n");
        return 0;
    }
    if (std::string(argv[1]) == "eq" && argc >= 3 && std::string(argv[2]) == "list") {
        std::printf("built-in:\n");
        for (const EqFactoryPreset& fp : eq_factory_presets())
            std::printf("  %s\n", fp.name);
        DIR* d = opendir(eq_profile_dir().c_str());
        if (!d) { std::printf("\nno saved profiles yet (%s)\n", eq_profile_dir().c_str()); return 0; }
        std::printf("\nsaved in %s:\n", eq_profile_dir().c_str());
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 4 && n.compare(n.size() - 4, 4, ".txt") == 0)
                std::printf("  %s\n", n.substr(0, n.size() - 4).c_str());
        }
        closedir(d);
        return 0;
    }

    // Handled before the compatibility check: stopping a stale engine is
    // exactly what you need after a version bump.
    if (std::string(argv[1]) == "quit") {
        const pid_t pid = engine_pid_unchecked();
        if (pid <= 0) { std::fprintf(stderr, "bb-ctl: no engine running\n"); return 1; }
        if (kill(pid, SIGTERM) != 0) { perror("bb-ctl: kill"); return 1; }
        std::printf("stopped engine pid %d\n", pid);
        return 0;
    }

    Shared* s = map_shm();
    if (!s) return 1;
    const std::string cmd = argv[1];

    if (cmd == "status") {
        std::printf("engine pid %d   heartbeat %u   rate %.0f   dsp load %.1f%%\n\n",
                    s->engine_pid.load(), s->engine_heartbeat.load(),
                    s->samplerate.load(), s->dsp_load.load() / 10.0);
        char hw[kHwStrips][kNameLen] = {}, out[kPhysBuses][kNameLen] = {};
        uint32_t seq = 0;
        for (int t = 0; t < 8 && !routing_read(s->routing, seq, hw, out); ++t) {}
        char lstrip[kStrips][kLabelLen], lbus[kBuses][kLabelLen];
        bool lok = false;
        for (int t = 0; t < 16 && !lok; ++t) lok = labels_read(s->labels, lstrip, lbus);
        std::printf("%-12s %7s %5s %5s %5s  %-5s %-5s %-5s %-3s  routing\n",
                    "STRIP", "GAIN", "MUTE", "SOLO", "MONO", "GATE", "COMP", "AUD", "EQ");
        for (int i = 0; i < kStrips; ++i) {
            StripParams& p = s->strip[i];
            std::printf("%-12s %6.1f  %5d %5d %5d  %5.1f %5.1f %5.1f %-3s ",
                (lok && lstrip[i][0]) ? lstrip[i] : kStripName[i], p.gain_db.load(), p.mute.load(), p.solo.load(), p.mono.load(),
                p.gate.load(), p.comp.load(), p.audibility.load(),
                p.eq.on.load() ? "ON" : "-");
            for (int b = 0; b < kBuses; ++b)
                std::printf("%s%s ", kBusName[b], p.bus_on[b].load() ? "*" : "-");
            if (i < kHwStrips) {
                // Render "cable:N" the way the GUI labels it.
                if (std::strncmp(hw[i], kCablePrefix, std::strlen(kCablePrefix)) == 0)
                    std::printf("  <- BetterBanana Cable %d", atoi(hw[i] + std::strlen(kCablePrefix)) + 1);
                else
                    std::printf("  <- %s", hw[i][0] ? hw[i] : "(unassigned)");
            }
            std::printf("\n");
        }
        std::printf("\n%-12s %7s %5s %5s %5s  %-12s %8s %8s %8s %7s %7s  device\n",
                    "BUS", "GAIN", "MUTE", "MONO", "EQ", "MODE",
                    "LATENCY", "DELAY", "ARRIVES", "LUFS-S", "LUFS-I");
        for (int b = 0; b < kBuses; ++b) {
            BusParams& p = s->bus[b];
            // B1 and B2 are what other applications record from, so they have
            // no mode to show rather than a mode that is always Normal.
            const char* mode = b < kPhysBuses ? bus_layout(p.mode.load()).name : "-";
            char lat[16] = "       -", arr[16] = "       -";
            if (b < kPhysBuses) {
                const float v = s->out_latency_ms[b].load();
                if (v >= 0.0f) std::snprintf(lat, sizeof(lat), "%6.1fms", v);
                // What the listener actually gets: the device plus whatever the
                // mixer is holding it back by. This is the column that has to
                // read the same across outputs, and the one nobody could see
                // without adding the other two up in their head.
                const float a = arrival_ms(v, p.delay_ms.load());
                if (a >= 0.0f) std::snprintf(arr, sizeof(arr), "%6.1fms", a);
            }
            std::printf("%-12s %6.1f  %5d %5d %5d  %-12s %8s %6.1fms %8s %7.1f %7.1f  %s\n",
                (lok && lbus[b][0]) ? lbus[b] : kBusName[b], p.gain_db.load(),
                p.mute.load(), p.mono.load(), p.eq.on.load(), mode,
                lat, p.delay_ms.load(), arr,
                s->meters.bus_lufs_s[b].load(), s->meters.bus_lufs_i[b].load(),
                b < kPhysBuses ? (out[b][0] ? out[b] : "(unassigned)") : "(virtual source)");
        }
        const char* st[] = { "idle", "RECORDING", "PLAYING" };
        std::printf("\nDUCKER    %s  threshold %.1f dB  attack %.0f ms  release %.0f ms  env %.2f\n",
            s->duck_enabled.load() ? "ON " : "off", s->duck_threshold_db.load(),
            s->duck_attack_ms.load(), s->duck_release_ms.load(), s->meters.duck_env.load());
        std::printf("          ");
        for (int i = 0; i < kStrips; ++i) {
            const bool k = s->strip[i].duck_key.load() != 0;
            const float d = s->strip[i].duck_depth_db.load();
            if (k) std::printf("[%s=KEY] ", (lok && lstrip[i][0]) ? lstrip[i] : kStripName[i]);
            else if (d < -0.05f) std::printf("[%s %.0fdB] ", (lok && lstrip[i][0]) ? lstrip[i] : kStripName[i], d);
        }
        std::printf("\n");

        std::printf("\nRECORDER  %s   src=%s  written=%u  played=%u/%u  gain=%.1f  loop=%d\n",
            st[clampi(s->rec.state.load(), 0, 2)], kBusName[clampi(s->rec.source_bus.load(), 0, kBuses-1)],
            s->rec.frames_written.load(), s->rec.frames_played.load(),
            s->rec.total_frames.load(), s->rec.gain_db.load(), s->rec.loop.load());
        std::printf("          play routing: ");
        for (int b = 0; b < kBuses; ++b) std::printf("%s%s ", kBusName[b], s->rec.bus_on[b].load() ? "*" : "-");
        std::printf("\n");

        VbanOutCfg vout[kVbanStreams] = {};
        VbanInCfg  vin [kVbanStreams] = {};
        bool vok = false;
        for (int t = 0; t < 16 && !vok; ++t) vok = vban_read(s->vban, vout, vin);
        std::printf("\nVBAN      %-4s %-9s %-18s %-6s %s\n", "#", "DIR", "NAME", "PORT", "DETAIL");
        if (vok) {
            for (int i = 0; i < kVbanStreams; ++i) {
                const VbanOutCfg& o = vout[i];
                if (o.enabled) std::printf("          %-4d %-9s %-18s %-6d -> %s  from %s\n",
                    i + 1, "out", o.name, o.port, o.host[0] ? o.host : "(no host)",
                    kBusName[clampi(o.source_bus, 0, kBuses - 1)]);
            }
            for (int i = 0; i < kVbanStreams; ++i) {
                const VbanInCfg& n = vin[i];
                if (n.enabled) std::printf("          %-4d %-9s %-18s %-6d <- source bb_vban_in_%d\n",
                    i + 1, "in", n.name, n.port, i + 1);
            }
        }

        // Pre-fader buses take each strip at its send, not its fader. Shown as
        // its own block, after everything else, so nothing that reads the
        // tables above has to learn about it.
        for (int b = 0; b < kBuses; ++b) {
            if (!s->bus[b].prefader.load()) continue;
            std::printf("\nPRE-FADER %-3s sends:", kBusName[b]);
            for (int i = 0; i < kStrips; ++i) {
                const char* nm = (lok && lstrip[i][0]) ? lstrip[i] : kStripName[i];
                const float d = s->strip[i].send_db[b].load();
                if (!s->strip[i].bus_on[b].load()) std::printf("  [%s -]", nm);
                else if (!(d > kSendOffDb))         std::printf("  [%s off]", nm);
                else                                std::printf("  [%s %+.1f]", nm, d);
            }
            std::printf("\n");
        }
        static const char* const al_state[] = { "off", "tracking", "holding (too quiet to judge)",
                                                "holding (ducker active)", "at its limit" };
        for (int b = 0; b < kBuses; ++b) {
            if (!s->bus[b].al_on.load()) continue;
            const int st = clampi(s->meters.bus_al_state[b].load(), 0, 4);
            std::printf("\nAUTO-LEVEL %-3s target %.1f LUFS  limits +%.0f/-%.0f dB  now %+.1f dB  %s\n",
                kBusName[b], s->bus[b].al_target.load(), s->bus[b].al_max_boost.load(),
                s->bus[b].al_max_cut.load(), s->meters.bus_al_db[b].load(), al_state[st]);
        }
        return 0;
    }

    // The screen-share stream, as stable "key value" lines: the one place a
    // script should read stream state from, rather than scraping the tables.
    if (cmd == "stream" && (argc == 2 || (argc == 3 && std::string(argv[2]) == "status"))) {
        static const char* const sink[]  = { "absent", "creating", "owned", "external", "failed" };
        static const char* const mode[]  = { "off", "echo", "on" };
        static const char* const guard[] = { "off", "idle", "echo-only", "own-capture",
                                             "fallback", "bus-missing" };
        const int b = stream_bus(s);
        std::printf("sink %s\n", sink[clampi(s->stream.sink_state.load(), 0, 4)]);
        std::printf("bus %s\n", b >= 0 ? kBusName[b] : "none");
        std::printf("guard_mode %s\n", mode[clampi(s->stream_guard_mode.load(), 0, 2)]);
        std::printf("guard %s\n", guard[clampi(s->stream.guard_state.load(), 0, 5)]);
        std::printf("captures %d\n", s->stream.captures.load());
        std::printf("links_made %u\n", s->stream.links_made.load());
        std::printf("echo_dropped %u\n", s->stream.echo_dropped.load());
        std::printf("dup_dropped %u\n", s->stream.dup_dropped.load());
        std::printf("relink_fights %u\n", s->stream.relink_fights.load());
        if (b >= 0) {
            std::printf("prefader %d\n", s->bus[b].prefader.load());
            std::printf("autolevel %s\n", s->bus[b].al_on.load() ? "on" : "off");
            std::printf("autolevel_db %+.1f\n", s->meters.bus_al_db[b].load());
            std::printf("lufs_s %.1f\n", s->meters.bus_lufs_s[b].load());
        }
        return 0;
    }
    if (cmd == "stream" && argc >= 3 && std::string(argv[2]) == "setup") {
        StreamSetupOpts o;
        bool dry = false;
        for (int k = 3; k < argc; ++k) {
            const std::string a = argv[k];
            if      (a == "--dry-run")   dry = true;
            else if (a == "--bus-only")  o.bus_only = true;
            else if (a == "--autolevel") o.autolevel = true;
            else if (a == "--bus" && k + 1 < argc) o.bus = bus_index(argv[++k]);
            else if (bus_index(a.c_str()) >= 0) o.bus = bus_index(a.c_str());
            else { std::fprintf(stderr, "stream setup [A1|A2|A3] [--bus-only] [--autolevel] [--dry-run]\n"); return 1; }
        }
        const StreamSetupPlan plan = plan_stream_setup(s, o);
        if (!plan.ok) { std::fprintf(stderr, "error: %s\n", plan.error.c_str()); return 1; }
        std::printf("Stream bus: %s%s\n", kBusName[plan.bus], plan.reused ? " (already set up)" : "");
        if (plan.actions.empty()) std::printf("  nothing to change\n");
        for (const auto& a : plan.actions) std::printf("  %s\n", a.what.c_str());
        if (dry) { std::printf("--dry-run: nothing was changed.\n"); return 0; }
        apply_stream_setup(s, plan);
        std::printf("\nMicrophones are left off it: Discord already sends your voice.\n"
                    "Each strip's STREAM send now sets what viewers hear from it, and its\n"
                    "fader only what you hear: bb-ctl strip <i> send <dB>.\n"
                    "Share your ENTIRE SCREEN in Discord; bb-ctl stream shows what is happening.\n");
        return 0;
    }
    if (cmd == "stream" && argc >= 4 && std::string(argv[2]) == "guard") {
        const std::string m = argv[3];
        if      (m == "off")  s->stream_guard_mode.store(kGuardModeOff);
        else if (m == "echo") s->stream_guard_mode.store(kGuardModeEcho);
        else if (m == "on")   s->stream_guard_mode.store(kGuardModeOn);
        else { std::fprintf(stderr, "stream guard off|echo|on\n"); return 1; }
        return 0;
    }

    if (cmd == "meters") {
        const int n = argc > 2 ? atoi(argv[2]) : 1;
        for (int k = 0; k < n; ++k) {
            if (k) usleep(100000);
            std::printf("\n");
            for (int i = 0; i < kStrips; ++i) {
                std::printf("  %-7s pre ", kStripName[i]);
                bar(std::max(s->meters.strip_pre[i][0].load(), s->meters.strip_pre[i][1].load()));
                std::printf("   post ");
                bar(std::max(s->meters.strip_post[i][0].load(), s->meters.strip_post[i][1].load()));
                std::printf("\n");
            }
            for (int b = 0; b < kBuses; ++b) {
                std::printf("  BUS %-3s     ", kBusName[b]);
                bar(std::max(s->meters.bus_out[b][0].load(), s->meters.bus_out[b][1].load()));
                std::printf("\n");
            }
        }
        return 0;
    }

    if (cmd == "strip" && argc >= 4) {
        const int i = atoi(argv[2]);
        if (i < 0 || i >= kStrips) { std::fprintf(stderr, "strip 0..%d\n", kStrips - 1); return 1; }
        StripParams& p = s->strip[i];
        const std::string w = argv[3];
        // "toggle" flips the current value; that is what a global hotkey binds to.
        auto flag = [&](ai& target, const char* v) {
            const bool tog = std::strcmp(v, "toggle") == 0;
            target.store(tog ? (target.load() ? 0 : 1) : (atoi(v) ? 1 : 0));
            // Only a toggle reports back, so a hotkey can show the new state
            // while scripted 0/1 calls stay quiet.
            if (tog) std::printf("%d\n", target.load());
        };
        if      (w == "gain" && argc >= 5) p.gain_db.store(clampf(atof(argv[4]), -60.0f, 12.0f));
        else if (w == "mute" && argc >= 5) flag(p.mute, argv[4]);
        else if (w == "solo" && argc >= 5) flag(p.solo, argv[4]);
        else if (w == "mono" && argc >= 5) flag(p.mono, argv[4]);
        else if (w == "key"  && argc >= 5) flag(p.duck_key, argv[4]);
        else if (w == "duck" && argc >= 5) p.duck_depth_db.store(clampf(atof(argv[4]), -60.0f, 0.0f));
        else if (w == "gate" && argc >= 5) p.gate.store(clampf(atof(argv[4]), 0.0f, 10.0f));
        else if (w == "comp" && argc >= 5) p.comp.store(clampf(atof(argv[4]), 0.0f, 10.0f));
        else if (w == "aud"  && argc >= 5) p.audibility.store(clampf(atof(argv[4]), 0.0f, 10.0f));
        else if (w == "pan"  && argc >= 5) p.pan_x.store(clampf(atof(argv[4]), -1.0f, 1.0f));
        else if (w == "eq"   && argc >= 7) {
            p.eq_low.store (clampf(atof(argv[4]), -12.0f, 12.0f));
            p.eq_mid.store (clampf(atof(argv[5]), -12.0f, 12.0f));
            p.eq_high.store(clampf(atof(argv[6]), -12.0f, 12.0f));
        }
        else if (w == "eqon"   && argc >= 5) p.eq.on.store(atoi(argv[4]) ? 1 : 0);
        else if (w == "delay"  && argc >= 5) p.delay_ms.store(clamp_delay(atof(argv[4])));
        else if (w == "preamp" && argc >= 5) p.eq.preamp_db.store(clampf(atof(argv[4]), -24.0f, 12.0f));
        else if (w == "band" && argc >= 8) {
            if (!set_band(p.eq, argc, argv)) return 1;
        }
        else if (w == "fx" && argc >= 5) {
            if (!set_fx(p.fx, argc, argv)) return 1;
        }
        else if (w == "bus" && argc >= 6) {
            const int b = bus_index(argv[4]);
            if (b < 0) { std::fprintf(stderr, "bus must be A1..A3,B1,B2\n"); return 1; }
            p.bus_on[b].store(atoi(argv[5]) ? 1 : 0);
        }
        else if (w == "send" && argc >= 5) {
            // "send <dB>" is the stream bus; "send <bus> <dB>" names one.
            int b = -1;
            const char* val = argv[4];
            if (argc >= 6) {
                b = bus_index(argv[4]);
                if (b < 0) { std::fprintf(stderr, "bus must be A1..A3,B1,B2\n"); return 1; }
                val = argv[5];
            } else {
                b = stream_bus(s);
                if (b < 0) {
                    std::fprintf(stderr, "no stream bus is set up; name the bus: "
                                         "strip %d send <A1..B2> <dB>\n", i);
                    return 1;
                }
            }
            p.send_db[b].store(clamp_send(atof(val)));
            if (!s->bus[b].prefader.load())
                std::fprintf(stderr, "note: %s is post-fader, so the send has no effect "
                                     "until `bus %s prefader 1`\n", kBusName[b], kBusName[b]);
        }
        else { usage(); return 1; }
        return 0;
    }

    if (cmd == "bus" && argc == 4 && std::string(argv[2]) == "align"
                    && std::string(argv[3]) == "clear") {
        int n = 0;
        for (int b = 0; b < kPhysBuses; ++b) {
            const float d = s->bus[b].delay_ms.load();
            if (d <= 0.0f) continue;
            s->bus[b].delay_ms.store(0.0f);
            std::printf("A%d  was held back %.1f ms, now straight through\n", b + 1, d);
            ++n;
        }
        if (!n) std::printf("no output was being held back\n");
        return 0;
    }

    if (cmd == "bus" && argc == 3 && std::string(argv[2]) == "align") {
        char hw[kHwStrips][kNameLen], obo[kPhysBuses][kNameLen];
        uint32_t rseq = 0;
        bool rok = false;
        for (int t = 0; t < 16 && !rok; ++t) rok = routing_read(s->routing, rseq, hw, obo);

        float lat[kPhysBuses], want[kPhysBuses];
        bool  inc[kPhysBuses];
        for (int b = 0; b < kPhysBuses; ++b) {
            lat[b]  = s->out_latency_ms[b].load();
            want[b] = s->bus[b].delay_ms.load();
            // The screen-share sink is heard by people somewhere else, on their
            // own timeline. Delaying it only makes them wait.
            inc[b] = !rok || std::strcmp(obo[b], kStreamSinkName) != 0;
        }
        if (!align_delays(lat, want, kPhysBuses, inc)) {
            std::fprintf(stderr,
                "bb-ctl: PipeWire has not reported a latency for any output that "
                "can be aligned.\n        Assign a device to at least one A bus "
                "and try again.\n");
            return 1;
        }
        for (int b = 0; b < kPhysBuses; ++b) {
            s->bus[b].delay_ms.store(want[b]);
            if (!inc[b])
                std::printf("A%d  %-24s excluded (capture only)\n", b + 1, obo[b]);
            else if (lat[b] < 0.0f)
                std::printf("A%d  latency unknown          delay unchanged\n", b + 1);
            else
                std::printf("A%d  latency %7.1f ms     delay %7.1f ms     arrives %7.1f ms\n",
                            b + 1, lat[b], want[b], lat[b] + want[b]);
        }
        {
            const float spread = arrival_spread_ms(lat, want, kPhysBuses, inc);
            if (spread >= 0.0f)
                std::printf("\nEverything counted now arrives within %.1f ms of the "
                            "slowest. `bb-ctl click on` to hear it.\n", spread);
        }
        return 0;
    }

    // The whole alignment picture in words, for when the GUI is not up. Same
    // arithmetic and the same verdict the dialog leads with, so the two cannot
    // drift apart into two different answers.
    if (cmd == "timing" && argc == 2) {
        char hw[kHwStrips][kNameLen], obo[kPhysBuses][kNameLen];
        char hwd[kHwStrips][kNameLen], obod[kPhysBuses][kNameLen];
        uint32_t rseq = 0;
        bool rok = false;
        for (int t = 0; t < 16 && !rok; ++t)
            rok = routing_read(s->routing, rseq, hw, obo, hwd, obod);

        float lat[kPhysBuses], del[kPhysBuses];
        bool  inc[kPhysBuses];
        std::printf("OUTPUTS - what you hear\n");
        for (int b = 0; b < kPhysBuses; ++b) {
            lat[b] = s->out_latency_ms[b].load();
            del[b] = s->bus[b].delay_ms.load();
            const char* node = rok ? obo[b] : "";
            const char* desc = rok && obod[b][0] ? obod[b] : node;
            inc[b] = node[0] && std::strcmp(node, kStreamSinkName) != 0;
            const bool bt = std::strstr(node, "bluez") != nullptr;
            const float a = arrival_ms(lat[b], del[b]);

            char dv[16], ar[16];
            fmt_ms(dv, sizeof(dv), lat[b]);
            fmt_ms(ar, sizeof(ar), a);
            std::printf("  A%d  %-30.30s  device %s  + delay %6.1f ms  = %s",
                        b + 1, node[0] ? desc : "(unassigned)", dv, del[b], ar);
            if (!inc[b] && node[0]) std::printf("   not counted (capture only)");
            else if (bt)            std::printf("   Bluetooth");
            std::printf("\n");
        }

        int early = -1, late = -1;
        const float spread = arrival_spread_ms(lat, del, kPhysBuses, inc, &early, &late);

        // Checked before the gap, and it wins: a delay left over from a device
        // that is gone reads as an ordinary gap, and "align" is the wrong
        // answer to it.
        float want[kPhysBuses];
        const float excess = excess_delay_ms(lat, del, kPhysBuses, inc, want);
        int worst = -1;
        for (int b = 0; b < kPhysBuses; ++b) {
            if (!inc[b] || lat[b] < 0.0f) continue;
            if (worst < 0 || del[b] - want[b] > del[worst] - want[worst]) worst = b;
        }

        std::printf("\n");
        if (excess > 1.0f && worst >= 0) {
            std::printf("  A%d is held back %.1f ms more than anything needs - that is\n"
                        "  why it sounds late. Alignment pads an output to meet the\n"
                        "  slowest device in the set; unplug that device and the padding\n"
                        "  stays behind.\n"
                        "  Run `bb-ctl bus align clear` to put every output straight\n"
                        "  through, or `bb-ctl bus align` to redo it for what is plugged\n"
                        "  in now.\n", worst + 1, excess);
        } else if (spread < 0.0f) {
            std::printf("  Only one counted output has a reported latency, so there is\n"
                        "  nothing to line it up against.\n");
        } else if (gap_verdict(spread) == kGapTogether) {
            std::printf("  Everything counted arrives together, within %.1f ms.\n", spread);
        } else {
            std::printf("  A%d is %.1f ms ahead of A%d - you would hear that as %s.\n"
                        "  Run `bb-ctl bus align` to hold A%d back to meet it.\n",
                        early + 1, spread, late + 1, gap_sounds_like(gap_verdict(spread)),
                        early + 1);
        }

        std::printf("\nINPUTS - what the mixer hears\n");
        for (int i = 0; i < kHwStrips; ++i) {
            const char* node = rok ? hw[i] : "";
            const char* desc = rok && hwd[i][0] ? hwd[i] : node;
            // A virtual cable has no description of its own; name it the way
            // the mixer's own device list does rather than by its node name.
            char cable[kNameLen];
            if (node[0] && std::strncmp(node, kCablePrefix, std::strlen(kCablePrefix)) == 0) {
                std::snprintf(cable, sizeof(cable), "BetterBanana Cable %d",
                              atoi(node + std::strlen(kCablePrefix)) + 1);
                desc = cable;
            }
            const float l = s->in_latency_ms[i].load();
            const float d = s->strip[i].delay_ms.load();
            char dv[16], ar[16];
            fmt_ms(dv, sizeof(dv), l);
            fmt_ms(ar, sizeof(ar), arrival_ms(l, d));
            std::printf("  %d   %-30.30s  device %s  + delay %6.1f ms  = %s\n",
                        i + 1, node[0] ? desc : "(unassigned)", dv, d, ar);
        }

        float slowest = -1.0f;
        for (int b = 0; b < kPhysBuses; ++b)
            if (inc[b]) { const float a = arrival_ms(lat[b], del[b]);
                          if (a > slowest) slowest = a; }
        if (slowest >= 0.0f)
            std::printf("\nCounted outputs land %.1f ms after an application plays a sound,\n"
                        "and a video player is told nothing about it - it only sees the\n"
                        "mixer's own virtual sink. Give it the figure back:\n"
                        "    mpv --audio-delay=%.3f      (negative delays the video)\n"
                        "    VLC  Tools -> Track synchronisation -> %.0f ms\n",
                        slowest, -slowest / 1000.0, -slowest);
        return 0;
    }

    // The tick. Runs on every output that `bus align` would count, from one
    // shared clock: one tick means they agree, two means they do not.
    if (cmd == "click" && argc >= 3) {
        const std::string what = argv[2];
        if (what == "off") {
            s->click_mask.store(0);
            std::printf("tick stopped\n");
            return 0;
        }
        if (what != "on") { usage(); return 1; }

        char hw[kHwStrips][kNameLen], obo[kPhysBuses][kNameLen];
        uint32_t rseq = 0;
        bool rok = false;
        for (int t = 0; t < 16 && !rok; ++t) rok = routing_read(s->routing, rseq, hw, obo);

        int mask = 0, n = 0;
        if (argc > 3) {
            // An explicit list, for testing one pair - or a bus the automatic
            // choice leaves out, like the screen-share sink.
            for (int i = 3; i < argc; ++i) {
                const int b = bus_index(argv[i]);
                if (b < 0 || b >= kPhysBuses) {
                    std::fprintf(stderr, "bb-ctl: click takes A1..A3, not '%s'\n", argv[i]);
                    return 1;
                }
                if (!(mask & (1 << b))) { mask |= 1 << b; ++n; }
            }
        } else {
            for (int b = 0; b < kPhysBuses; ++b) {
                if (!rok || !obo[b][0]) continue;
                // Same rule as aligning: the screen-share sink is heard by
                // people somewhere else, and they did not ask for a tick.
                if (std::strcmp(obo[b], kStreamSinkName) == 0) continue;
                mask |= 1 << b;
                ++n;
            }
        }
        if (!mask) {
            std::fprintf(stderr, "bb-ctl: no A bus has an output device to tick.\n");
            return 1;
        }
        s->click_mask.store(mask);
        std::printf("ticking on %d output%s every %.0f ms. One tick means they agree;\n"
                    "a flam means they do not - `bb-ctl bus A1 delay <ms>` to close it.\n"
                    "Stops on `bb-ctl click off`, or by itself after %d s.\n",
                    n, n == 1 ? "" : "s", (double)kClickPeriodMs, kClickMaxSec);
        return 0;
    }

    if (cmd == "loudness" && argc >= 3 && std::string(argv[2]) == "reset") {
        send_cmd(s, kCmdResetLoudness);
        std::printf("integrated loudness measurement restarted\n");
        return 0;
    }

    if (cmd == "bus" && argc >= 5) {
        const int b = bus_index(argv[2]);
        if (b < 0) { std::fprintf(stderr, "bus must be A1..A3,B1,B2\n"); return 1; }
        BusParams& p = s->bus[b];
        const std::string w = argv[3];
        if      (w == "gain") p.gain_db.store(clampf(atof(argv[4]), -60.0f, 12.0f));
        else if (w == "mute") p.mute.store(atoi(argv[4]) ? 1 : 0);
        else if (w == "mono") p.mono.store(atoi(argv[4]) ? 1 : 0);
        else if (w == "eq")   p.eq.on.store(atoi(argv[4]) ? 1 : 0);
        else if (w == "delay") p.delay_ms.store(clamp_delay(atof(argv[4])));
        else if (w == "prefader") {
            const bool keep = argc >= 6 && std::string(argv[5]) == "--keep-sends";
            set_prefader(s, b, atoi(argv[4]) != 0, keep);
        }
        else if (w == "autolevel") {
            const std::string what = argv[4];
            if      (what == "on"  || what == "1") p.al_on.store(1);
            else if (what == "off" || what == "0") p.al_on.store(0);
            else if (what == "target" && argc >= 6)
                p.al_target.store(clampf(atof(argv[5]), kAlTargetMin, kAlTargetMax));
            else if (what == "boost" && argc >= 6)
                p.al_max_boost.store(clampf(atof(argv[5]), 0.0f, kAlRangeMax));
            else if (what == "cut" && argc >= 6)
                p.al_max_cut.store(clampf(atof(argv[5]), 0.0f, kAlRangeMax));
            else { usage(); return 1; }
        }
        else if (w == "mode") {
            if (b >= kPhysBuses) {
                std::fprintf(stderr, "only A1..A3 have modes; B1 and B2 are what "
                                     "other applications record from and are always "
                                     "stereo\n");
                return 1;
            }
            // A number or a name, matched loosely: "5.1" and "up-mix 5.1" and
            // "upmix51" should all land on the same mode.
            const std::string want = squash(argv[4]);
            int found = -1;
            for (int m = 0; m < kBusModeCount; ++m)
                if (squash(bus_layout(m).name) == want) { found = m; break; }
            // "5.1" should find "Up-mix 5.1" without anyone having to type the
            // prefix. Only accept a suffix that matches exactly one mode.
            if (found < 0 && !want.empty()) {
                int hits = 0;
                for (int m = 0; m < kBusModeCount; ++m) {
                    const std::string n = squash(bus_layout(m).name);
                    if (n.size() >= want.size() &&
                        n.compare(n.size() - want.size(), want.size(), want) == 0) {
                        found = m; ++hits;
                    }
                }
                if (hits != 1) found = -1;
            }
            if (found < 0) {
                char* end = nullptr;
                const long n = std::strtol(argv[4], &end, 10);
                if (end && *end == 0 && n >= 0 && n < kBusModeCount) found = (int)n;
            }
            if (found < 0) {
                std::fprintf(stderr, "unknown bus mode \"%s\". They are:\n", argv[4]);
                for (int m = 0; m < kBusModeCount; ++m)
                    std::fprintf(stderr, "  %-14s %d ch   %s\n",
                                 bus_layout(m).name, bus_layout(m).channels,
                                 bus_layout(m).help);
                return 1;
            }
            p.mode.store(found);
            std::printf("A%d is %s (%d ch)\n", b + 1,
                        bus_layout(found).name, bus_layout(found).channels);
        }
        else if (w == "preamp") p.eq.preamp_db.store(clampf(atof(argv[4]), -24.0f, 12.0f));
        else if (w == "band" && argc >= 8) {
            if (!set_band(p.eq, argc, argv)) return 1;
        }
        else { usage(); return 1; }
        return 0;
    }

    if (cmd == "eq" && argc >= 3) {
        const std::string w = argv[2];

        // A bare name is a profile: a saved one first, then a built-in. Anything
        // with a slash or a .txt suffix is taken as a literal file, so an AutoEq
        // download can be applied straight from where it landed.
        auto resolve = [](const std::string& n, EqProfile& out) -> bool {
            const bool literal = n.find('/') != std::string::npos
                              || (n.size() > 4 && n.compare(n.size() - 4, 4, ".txt") == 0);
            if (literal) return eq_read_file(out, n.c_str());
            const std::string path = eq_profile_dir() + "/" + n + ".txt";
            if (eq_read_file(out, path.c_str())) { out.name = n; return true; }
            return eq_factory_profile(n, out);
        };

        // Everything past "list" names a target first.
        if (argc < 4) { usage(); return 1; }
        std::string label;
        EqParams* eq = eq_target(s, argv[3], label);
        if (!eq) {
            std::fprintf(stderr, "target must be A1..A3, B1, B2, or s0..s%d\n", kStrips - 1);
            return 1;
        }

        if (w == "show") {
            std::printf("%s", eq_format_apo(eq_capture(*eq, label)).c_str());
            return 0;
        }
        if (w == "flat") {
            EqProfile flat;
            eq_apply(*eq, flat);
            std::printf("%s EQ reset to flat\n", label.c_str());
            return 0;
        }
        if (w == "preamp") {
            const float pa = eq_suggest_preamp(eq_capture(*eq));
            eq->preamp_db.store(pa);
            std::printf("%s preamp %.1f dB\n", label.c_str(), pa);
            return 0;
        }
        if (w == "load" && argc >= 5) {
            EqProfile prof;
            if (!resolve(argv[4], prof)) {
                std::fprintf(stderr, "bb-ctl: no EQ profile '%s' (try: bb-ctl eq list)\n", argv[4]);
                return 1;
            }
            eq_apply(*eq, prof);
            eq->on.store(1);
            std::printf("%s <- %s (%zu bands, preamp %.1f dB)\n", label.c_str(),
                        prof.name.empty() ? argv[4] : prof.name.c_str(),
                        prof.bands.size(), prof.preamp);
            return 0;
        }
        if (w == "save" && argc >= 5) {
            const std::string prof_name = argv[4];
            if (prof_name.empty() || prof_name.find('/') != std::string::npos ||
                prof_name.find("..") != std::string::npos || prof_name == ".") {
                std::fprintf(stderr, "bb-ctl: invalid profile name '%s'\n", argv[4]);
                return 1;
            }
            mkdir(preset_dir().c_str(), 0755);
            mkdir(eq_profile_dir().c_str(), 0755);
            const std::string path = eq_profile_dir() + "/" + prof_name + ".txt";
            if (!eq_write_file(eq_capture(*eq, prof_name), path.c_str())) {
                std::fprintf(stderr, "bb-ctl: cannot write %s\n", path.c_str());
                return 1;
            }
            std::printf("saved %s\n", path.c_str());
            return 0;
        }
        usage();
        return 1;
    }

    if (cmd == "route" && argc >= 5) {
        const std::string dir = argv[2];
        const char* name = argv[4];
        if (std::strcmp(name, "-") == 0) name = "";
        ShmWriteLock lk;
        routing_write_begin(s->routing);
        if (dir == "in") {
            const int i = atoi(argv[3]) - 1;
            if (i < 0 || i >= kHwStrips) { routing_write_end(s->routing); std::fprintf(stderr, "in 1..3\n"); return 1; }
            std::snprintf(s->routing.hw_in[i], kNameLen, "%s", name);
            // Asking for a route is a request to rebuild the link, not just to
            // record a name: the name may already be the one stored while the
            // stream sits on some other node. Bump so the engine relinks even
            // when nothing about the string changed.
            ++s->routing.hw_in_gen[i];
        } else if (dir == "out") {
            const int b = bus_index(argv[3]);
            if (b < 0 || b >= kPhysBuses) { routing_write_end(s->routing); std::fprintf(stderr, "out A1..A3\n"); return 1; }
            std::snprintf(s->routing.bus_out[b], kNameLen, "%s", name);
            ++s->routing.bus_out_gen[b];
        } else { routing_write_end(s->routing); usage(); return 1; }
        routing_write_end(s->routing);
        return 0;
    }

    if (cmd == "rec" && argc >= 3) {
        const std::string w = argv[2];
        if (w == "file" && argc >= 4) {
            ShmWriteLock lk;
            seqlock_write_begin(s->rec.cfg_seq);
            std::snprintf(s->rec.rec_path, kNameLen, "%s", argv[3]);
            seqlock_write_end(s->rec.cfg_seq);
        } else if (w == "bus" && argc >= 4) {
            const int b = bus_index(argv[3]);
            if (b < 0) { std::fprintf(stderr, "bus must be A1..A3,B1,B2\n"); return 1; }
            s->rec.source_bus.store(b);
        } else if (w == "start") send_cmd(s, kCmdRecStart);
        else if (w == "stop")    send_cmd(s, kCmdRecStop);
        else { usage(); return 1; }
        return 0;
    }

    if (cmd == "play" && argc >= 3) {
        const std::string w = argv[2];
        if (w == "file" && argc >= 4) {
            ShmWriteLock lk;
            seqlock_write_begin(s->rec.cfg_seq);
            std::snprintf(s->rec.play_path, kNameLen, "%s", argv[3]);
            seqlock_write_end(s->rec.cfg_seq);
        } else if (w == "start") send_cmd(s, kCmdPlayStart);
        else if (w == "stop")    send_cmd(s, kCmdPlayStop);
        else if (w == "gain" && argc >= 4) s->rec.gain_db.store(clampf(atof(argv[3]), -60.0f, 12.0f));
        else if (w == "loop" && argc >= 4) s->rec.loop.store(atoi(argv[3]) ? 1 : 0);
        else if (w == "bus"  && argc >= 5) {
            const int b = bus_index(argv[3]);
            if (b < 0) { std::fprintf(stderr, "bus must be A1..A3,B1,B2\n"); return 1; }
            s->rec.bus_on[b].store(atoi(argv[4]) ? 1 : 0);
        } else { usage(); return 1; }
        return 0;
    }

    if (cmd == "vban") {
        if (argc >= 3 && std::string(argv[2]) == "apply") { send_cmd(s, kCmdVbanReload); return 0; }
        if (argc < 5) { usage(); return 1; }
        const std::string dir = argv[2];
        const int i = atoi(argv[3]) - 1;
        if (i < 0 || i >= kVbanStreams) { std::fprintf(stderr, "stream 1..%d\n", kVbanStreams); return 1; }
        const std::string w = argv[4];
        if (dir == "out") {
            if (w == "host" && argc >= 6 && !vban_str_safe(argv[5], true)) {
                std::fprintf(stderr, "bb-ctl: invalid VBAN host\n"); return 1;
            }
            if (w == "name" && argc >= 6 && !vban_str_safe(argv[5], false)) {
                std::fprintf(stderr, "bb-ctl: invalid VBAN name\n"); return 1;
            }
            if (w == "port" && argc >= 6) {
                const int p = atoi(argv[5]);
                if (p < 1 || p > 65535) { std::fprintf(stderr, "port 1..65535\n"); return 1; }
            }
        } else if (dir == "in") {
            if (w == "name" && argc >= 6 && !vban_str_safe(argv[5], false)) {
                std::fprintf(stderr, "bb-ctl: invalid VBAN name\n"); return 1;
            }
            if (w == "port" && argc >= 6) {
                const int p = atoi(argv[5]);
                if (p < 1 || p > 65535) { std::fprintf(stderr, "port 1..65535\n"); return 1; }
            }
        } else { usage(); return 1; }
        ShmWriteLock lk;
        seqlock_write_begin(s->vban.seq);
        if (dir == "out") {
            VbanOutCfg& o = s->vban.out[i];
            if      (w == "on")  o.enabled = 1;
            else if (w == "off") o.enabled = 0;
            else if (w == "host" && argc >= 6) std::snprintf(o.host, sizeof(o.host), "%s", argv[5]);
            else if (w == "port" && argc >= 6) o.port = atoi(argv[5]);
            else if (w == "name" && argc >= 6) std::snprintf(o.name, sizeof(o.name), "%s", argv[5]);
            else if (w == "bus"  && argc >= 6) { const int b = bus_index(argv[5]); if (b >= 0) o.source_bus = b; }
        } else if (dir == "in") {
            VbanInCfg& n = s->vban.in[i];
            if      (w == "on")  n.enabled = 1;
            else if (w == "off") n.enabled = 0;
            else if (w == "port" && argc >= 6) n.port = atoi(argv[5]);
            else if (w == "name" && argc >= 6) std::snprintf(n.name, sizeof(n.name), "%s", argv[5]);
        }
        seqlock_write_end(s->vban.seq);
        return 0;
    }

    if (cmd == "label" && argc >= 4) {
        const std::string what = argv[2];
        const char* text = argc >= 5 ? argv[4] : "";
        int idx = -1;
        bool strip = (what == "strip");
        if (strip) idx = atoi(argv[3]);
        else if (what == "bus") idx = bus_index(argv[3]);
        else { usage(); return 1; }
        if (idx < 0 || idx >= (strip ? kStrips : kBuses)) {
            std::fprintf(stderr, "index out of range\n"); return 1;
        }
        ShmWriteLock lk;
        seqlock_write_begin(s->labels.seq);
        std::snprintf(strip ? s->labels.strip[idx] : s->labels.bus[idx], kLabelLen, "%s", text);
        seqlock_write_end(s->labels.seq);
        return 0;
    }

    if (cmd == "preset" && argc >= 3) {
        const std::string w = argv[2];
        // A bare name lands in the preset directory; anything with a slash or
        // a .bbp suffix is taken as a literal path.
        auto resolve = [](const char* n) {
            std::string v = n;
            if (v.find('/') != std::string::npos) return v;
            if (v.size() > 4 && v.compare(v.size() - 4, 4, ".bbp") == 0) return v;
            return presets_path() + "/" + v + ".bbp";
        };
        if (w == "list") {
            DIR* d = opendir(presets_path().c_str());
            if (!d) { std::printf("no presets yet (%s)\n", presets_path().c_str()); return 0; }
            std::printf("presets in %s:\n", presets_path().c_str());
            while (dirent* e = readdir(d)) {
                std::string n = e->d_name;
                if (n.size() > 4 && n.compare(n.size() - 4, 4, ".bbp") == 0)
                    std::printf("  %s\n", n.substr(0, n.size() - 4).c_str());
            }
            closedir(d);
            return 0;
        }
        if (w == "startup") {
            if (argc < 4) {
                const std::string name = startup_preset_name();
                if (name.empty()) std::printf("no startup preset set\n");
                else std::printf("%s  (%s)\n", name.c_str(), preset_path_for(name).c_str());
                return 0;
            }
            const std::string want = std::string(argv[3]) == "none" ? std::string() : argv[3];
            // Refuse to point at something that is not there: the error belongs
            // here, not in the engine log at next login.
            if (!want.empty() && access(preset_path_for(want).c_str(), R_OK) != 0) {
                std::fprintf(stderr, "bb-ctl: no preset '%s' (%s)\n",
                             want.c_str(), preset_path_for(want).c_str());
                return 1;
            }
            if (!set_startup_preset_name(want)) {
                std::fprintf(stderr, "bb-ctl: cannot write %s\n", startup_marker_path().c_str());
                return 1;
            }
            std::printf(want.empty() ? "startup preset cleared\n" : "startup preset: %s\n",
                        want.c_str());
            return 0;
        }
        if (argc < 4) { usage(); return 1; }
        const std::string path = resolve(argv[3]);
        if (w == "save") {
            mkdir(preset_dir().c_str(), 0755);
            mkdir(presets_path().c_str(), 0755);
            if (!save_preset(s, path.c_str())) {
                std::fprintf(stderr, "bb-ctl: cannot write %s\n", path.c_str());
                return 1;
            }
            std::printf("saved %s\n", path.c_str());
        } else if (w == "load") {
            if (!load_preset(s, path.c_str())) {
                std::fprintf(stderr, "bb-ctl: cannot read %s\n", path.c_str());
                return 1;
            }
            send_cmd(s, kCmdVbanReload);
            std::printf("loaded %s\n", path.c_str());
        } else { usage(); return 1; }
        return 0;
    }

    if (cmd == "duck" && argc >= 3) {
        const std::string w = argv[2];
        if      (w == "on")     s->duck_enabled.store(1);
        else if (w == "off")    s->duck_enabled.store(0);
        else if (w == "toggle") s->duck_enabled.store(s->duck_enabled.load() ? 0 : 1);
        else if (w == "threshold" && argc >= 4) s->duck_threshold_db.store(clampf(atof(argv[3]), -80.0f, 0.0f));
        else if (w == "attack"    && argc >= 4) s->duck_attack_ms.store(clampf(atof(argv[3]), 1.0f, 500.0f));
        else if (w == "release"   && argc >= 4) s->duck_release_ms.store(clampf(atof(argv[3]), 10.0f, 5000.0f));
        else { usage(); return 1; }
        return 0;
    }

    if (cmd == "clearclip") { send_cmd(s, kCmdClearClip); return 0; }
    if (cmd == "reset") { send_cmd(s, kCmdResetMeters); return 0; }

    usage();
    return 1;
}
