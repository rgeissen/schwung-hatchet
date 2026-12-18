/* Native checks on the built wrapper. They test the AUDIO, not the readback:
 * a parameter that reads back correctly and changes nothing is the failure
 * these exist to catch. */
#include "../src/dsp/hatchet_plugin.cpp"
#include <vector>
#include <ctime>

static plugin_api_v2_t *api; static void *inst; static int fails = 0;
static std::vector<int16_t> pcm;
static void render_ms(int ms) { int16_t b[256]; for (int i = 0; i < MOVE_SAMPLE_RATE * ms / 1000 / 128; i++) { api->render_block(inst, b, 128); pcm.insert(pcm.end(), b, b + 256); } }
static void midi(uint8_t a, uint8_t b, uint8_t c) { uint8_t m[3] = {a, b, c}; api->on_midi(inst, m, 3, 0); }
static double rms(size_t from) { double s = 0; for (size_t i = from; i < pcm.size(); i += 2) s += (double)pcm[i] * pcm[i]; return sqrt(s / ((pcm.size() - from) / 2 + 1)) / 32768.0; }
static void check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }
static void fresh() { if (inst) api->destroy_instance(inst); inst = api->create_instance(NULL, NULL); pcm.clear(); }
static std::vector<int16_t> take(const char *key, const char *val, const int *notes, int n) {
    fresh(); if (key) api->set_param(inst, key, val); api->set_param(inst, "loose", "0");
    render_ms(50); for (int i = 0; i < n; i++) midi(0x90, notes[i], 100); render_ms(600); return pcm;
}
static double diff(const std::vector<int16_t> &a, const std::vector<int16_t> &b) { double s = 0; for (size_t i = 0; i < a.size(); i += 2) { double d = a[i] - b[i]; s += d * d; } return sqrt(s / (a.size() / 2)) / 32768.0; }

int main() {
    api = move_plugin_init_v2(NULL);
    const int E[6] = {40, 47, 52, 56, 59, 64};

    fresh(); render_ms(100); check(rms(0) < 1e-5, "silent with nothing played");
    for (int i = 0; i < 6; i++) midi(0x90, E[i], 100);
    render_ms(3);
    char b[64]; api->get_param(inst, "polyphony", b, sizeof b); check(atoi(b) == 6, "an E chord lands on six different strings");
    size_t mark = pcm.size(); render_ms(500); check(rms(mark) > 0.02, "the chord is audible");
    for (int i = 0; i < 6; i++) midi(0x80, E[i], 0);
    render_ms(300); mark = pcm.size(); render_ms(300); check(rms(mark) < 0.002, "released strings stop (Ring 0)");
    api->get_param(inst, "polyphony", b, sizeof b); check(atoi(b) == 0, "all strings free after release");

    /* allocation */
    fresh(); hatchet_t *a = (hatchet_t *)inst;
    api->set_param(inst, "legato", "0");
    midi(0x90, 64, 100); render_ms(50); check(a->s[5].note == 64, "E4 goes to the open high string, not the 5th fret of B");
    midi(0x90, 64, 100); render_ms(50); check(held_count(a) == 1, "the same note again re-picks its string");
    midi(0x90, 65, 100); render_ms(50); check(a->s[4].note == 65, "F4 with the high string busy goes to the B string");
    midi(0x90, 38, 100); render_ms(50); check(a->s[0].note == 38, "drop-D low D plays on the low string");
    midi(0x90, 20, 100); render_ms(50); check(held_count(a) == 3, "a note below every string is ignored");

    /* every parameter with a zone has to change the SOUND, in the middle of its range too */
    auto base = take(NULL, NULL, E, 6);
    check(diff(base, take(NULL, NULL, E, 6)) == 0, "Loose 0 renders identically twice");
    check(diff(base, take("pickup", "0", E, 6)) > 1e-3, "pickup: Strat bridge differs from Strat neck");
    check(diff(base, take("pickup", "HB Bridge", E, 6)) > 1e-3, "pickup accepts its option name");
    check(diff(base, take("tone", "40", E, 6)) > 1e-3, "tone 40 differs from 85");
    check(diff(base, take("bright", "40", E, 6)) > 1e-4, "brightness 40 differs from 70");
    check(diff(base, take("pickpos", "70", E, 6)) > 1e-3, "pick position 70 differs from 40");
    check(diff(base, take("mute", "1", E, 6)) > 1e-3, "palm mute changes the sound");
    check(diff(base, take("strike", "90", E, 6)) > 1e-4, "pick hardness 90 differs from 50");
    check(diff(base, take("gain", "-6", E, 6)) > 1e-3, "volume -6 dB changes the level");
    check(diff(base, take("sustain", "50", E, 6)) > 1e-4, "sustain 50 differs from 100");
    { fresh(); api->set_param(inst, "loose", "60"); render_ms(50); for (int i = 0; i < 6; i++) midi(0x90, E[i], 100); render_ms(600);
      check(diff(base, pcm) > 1e-3, "Loose 60 differs from Loose 0"); }
    { fresh(); api->set_param(inst, "loose", "0"); render_ms(50); midi(0xE0, 0, 0x60); for (int i = 0; i < 6; i++) midi(0x90, E[i], 100); render_ms(600);
      check(diff(base, pcm) > 1e-3, "pitch bend moves the strings"); }

    /* ---- playing techniques ---- */
    { /* a chord played at once is strummed: low string first, the strings a few ms apart */
      fresh(); hatchet_t *h = (hatchet_t *)inst; render_ms(20);
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100);
      render_ms(3); uint64_t t[6]; bool ordered = true; uint64_t prev = 0;
      for (int s = 0; s < 6; s++) { t[s] = h->s[s].ev_active ? h->s[s].ev_at : h->s[s].onset; if (s && t[s] <= prev) ordered = false; prev = t[s]; }
      double span = (double)(t[5] - t[0]) / 44.1;
      printf("      (downstroke across six strings takes %.1f ms)\n", span);
      check(ordered, "a downstrum reaches the strings low to high");
      check(span > 15 && span < 70, "a strum takes tens of milliseconds, not zero and not a roll");
      render_ms(400); for (int i = 0; i < 6; i++) midi(0x80, E[i], 0);
      render_ms(200);
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100);
      render_ms(3); bool up = true; prev = ~0ull;
      for (int s = 0; s < 6; s++) { uint64_t ts = h->s[s].ev_active ? h->s[s].ev_at : h->s[s].onset; if (s && ts >= prev) up = false; prev = ts; }
      check(up, "the next chord soon after, with no clock, is an upstrum: high to low");
      render_ms(400); for (int i = 0; i < 6; i++) midi(0x80, E[i], 0); render_ms(1500);
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100);
      render_ms(3); check(h->s[0].onset < h->s[5].ev_at || (!h->s[5].ev_active && h->s[0].onset < h->s[5].onset), "after a rest the strum starts down again"); }
    { fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "strum", "0"); render_ms(20);
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100);
      render_ms(10); bool same = true; for (int s = 1; s < 6; s++) if (h->s[s].onset != h->s[0].onset) same = false;
      check(same, "Strum off: a chord sounds all at once"); }
    { /* a single line played legato is fretted, not picked */
      fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "legato", "1"); render_ms(20);
      midi(0x90, 69, 100); render_ms(150); int s = -1; for (int i = 0; i < 6; i++) if (h->s[i].note == 69) s = i;
      uint64_t first = h->s[s].onset;
      midi(0x90, 72, 100); render_ms(150);
      check(h->s[s].note == 72 && h->s[s].onset == first, "a note pressed while the last is held is a hammer-on on the same string");
      midi(0x80, 72, 0); render_ms(100);
      check(h->s[s].note == 69 && h->s[s].onset == first, "letting go of it pulls off back to the note still held");
      midi(0x80, 69, 0); render_ms(50); check(h->s[s].note < 0, "letting go of that releases the string");
      midi(0x90, 69, 100); render_ms(100); midi(0x80, 69, 0); render_ms(30); midi(0x90, 72, 100); render_ms(50);
      int picked = 0; for (int i = 0; i < 6; i++) if (h->s[i].note == 72 && h->s[i].onset > first) picked = 1;
      check(picked, "the same two notes played detached are both picked");
      midi(0x80, 72, 0); render_ms(300);
      midi(0x90, 60, 100); midi(0x90, 64, 100); render_ms(150); midi(0x90, 62, 100); render_ms(50);
      int n62 = 0; for (int i = 0; i < 6; i++) if (h->s[i].note == 62) n62++;
      int n60 = 0, n64 = 0; for (int i = 0; i < 6; i++) { if (h->s[i].note == 60) n60++; if (h->s[i].note == 64) n64++; }
      check(n62 == 1 && n60 == 1 && n64 == 1, "with a chord held, a new note is picked on its own string, not hammered");
      api->set_param(inst, "legato", "0"); midi(0x80, 60, 0); midi(0x80, 64, 0); midi(0x80, 62, 0); render_ms(300);
      midi(0x90, 69, 100); render_ms(150); midi(0x90, 72, 100); render_ms(50);
      int both = 0; for (int i = 0; i < 6; i++) if (h->s[i].note == 69 || h->s[i].note == 72) both++;
      check(both == 2, "Auto Legato off: an overlapping note is picked on another string"); }
    { /* hand position: after playing up the neck, E4 is fretted on the B string, not the open E */
      fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "legato", "0"); render_ms(20);
      for (int nt : {69, 71}) { midi(0x90, nt, 100); render_ms(120); midi(0x80, nt, 0); render_ms(30); }
      midi(0x90, 64, 100); render_ms(50);
      check(h->s[4].note == 64, "Hand Pos: in fifth position, E4 is the B string's 5th fret");
      api->set_param(inst, "handpos", "0"); midi(0x80, 64, 0); render_ms(30); midi(0x90, 64, 100); render_ms(50);
      check(h->s[5].note == 64, "Hand Pos off: E4 is the open high string"); }

    { /* with the transport running, strum direction follows the beat: down on it, up on the "and" */
      static double beat = 0.0;
      static host_api_v1_t host; memset(&host, 0, sizeof host); host.sample_rate = 44100;
      host.get_beat_position = []() -> double { return beat; };
      move_plugin_init_v2(&host);
      fresh(); hatchet_t *h = (hatchet_t *)inst; render_ms(20);
      auto dir = [&](double b) { beat = b; for (int i = 0; i < 6; i++) midi(0x90, E[i], 100); render_ms(3);
          uint64_t t0 = h->s[0].ev_active ? h->s[0].ev_at : h->s[0].onset, t5 = h->s[5].ev_active ? h->s[5].ev_at : h->s[5].onset;
          render_ms(200); for (int i = 0; i < 6; i++) midi(0x80, E[i], 0); render_ms(100); return t5 < t0 ? 1 : 0; };
      int d0 = dir(4.0), d1 = dir(4.5), d2 = dir(5.0), d3 = dir(5.5), d4 = dir(6.5);
      check(!d0 && d1 && !d2 && d3, "clock running: down on the beat, up on the and");
      check(d4, "clock running: two \"and\"s in a row are both upstrokes (the beat decides, not alternation)");
      move_plugin_init_v2(NULL); }

    { /* palm mute is a depth; dead notes keep the click and lose the pitch; choke lets go early */
      auto tail = [&](const char *k1, const char *v1, const char *k2, const char *v2, double &early, double &late) {
          fresh(); api->set_param(inst, "loose", "0"); if (k1) api->set_param(inst, k1, v1); if (k2) api->set_param(inst, k2, v2);
          render_ms(50); midi(0x90, 45, 110); size_t m0 = pcm.size(); render_ms(15); early = 20 * log10(rms(m0) + 1e-9);
          render_ms(185); size_t m1 = pcm.size(); render_ms(200); late = 20 * log10(rms(m1) + 1e-9); };
      double e0, l0, e5, l5, e10, l10, ed, ld, ec, lc;
      tail(NULL, NULL, NULL, NULL, e0, l0);
      tail("mute", "1", "mute_dep", "40", e5, l5);
      tail("mute", "1", "mute_dep", "100", e10, l10);
      tail("dead", "1", NULL, NULL, ed, ld);
      tail("choke", "60", NULL, NULL, ec, lc);
      printf("      (0.2-0.4 s level: open %.1f, mute 40%% %.1f, mute 100%% %.1f, dead %.1f, choke 60 ms %.1f dB)\n", l0, l5, l10, ld, lc);
      check(l0 > l5 + 3 && l5 > l10 + 3, "palm mute depth: more depth, shorter note, in steps");
      check(ld < l0 - 30, "dead notes: no pitch left after 200 ms");
      check(ed > e0 - 12, "dead notes: the first 15 ms (the click) is still there");
      check(lc < l0 - 20, "choke: the note is let go after 60 ms with the key still held"); }

    /* ---- strum shape ---- */
    { fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "roll", "60"); render_ms(20);
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100); render_ms(3);
      uint64_t t0 = ~0ull, t1 = 0; for (int s = 0; s < 6; s++) { uint64_t t = h->s[s].ev_active ? h->s[s].ev_at : h->s[s].onset; t0 = t < t0 ? t : t0; t1 = t > t1 ? t : t1; }
      printf("      (Roll 60 ms across six strings: %.0f ms)\n", (t1 - t0) / 44.1);
      check((t1 - t0) / 44.1 > 200, "Roll: a slow arpeggiated strum"); }
    { fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "up_rng", "High 3"); render_ms(20);
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100); render_ms(200);
      uint64_t low_onset = h->s[0].onset, high_onset = h->s[5].onset;
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100); render_ms(200);
      check(h->next_up == 0 && h->s[0].onset == low_onset && h->s[5].onset != high_onset, "Up Range High 3: an upstroke re-picks only the top strings"); }
    { fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "stroke", "Down Only"); render_ms(20);
      midi(0x90, 45, 120); render_ms(300); midi(0x80, 45, 0); render_ms(100); midi(0x90, 45, 120); render_ms(5);
      check(h->s[1].ev_up == 0 && h->next_up == 0, "Stroke Down Only: downstrokes only"); }
    { fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "drones", "1"); render_ms(20);
      midi(0x90, 52, 100); midi(0x90, 56, 100); midi(0x90, 59, 100); render_ms(80);
      int lowE = h->s[0].note == 40, highE = h->s[5].note == 64;
      check(lowE && highE, "Drones: an E major chord rings the open low and high E strings with it");
      int stray = 0; for (int s = 0; s < 6; s++) { int nn = h->s[s].note; if (nn >= 0 && nn % 12 != 4 && nn % 12 != 8 && nn % 12 != 11) stray = 1; }
      check(!stray, "Drones: nothing but the chord's own notes");
      midi(0x80, 52, 0); midi(0x80, 56, 0); render_ms(40); check(h->s[0].note == 40, "Drones ring on while any chord note is held");
      midi(0x80, 59, 0); render_ms(40); check(held_count(h) == 0, "Drones stop with the chord"); }

    /* ---- control protocol ---- */
    { fresh(); hatchet_t *h = (hatchet_t *)inst; render_ms(20);
      midi(0xB0, 21, 100); midi(0x90, 57, 100); render_ms(5); int s57 = -1; for (int s = 0; s < 6; s++) if (h->s[s].note == 57) s57 = s;
      check(s57 >= 0 && (h->s[s57].ev_active ? h->s[s57].ev_up : (int)*h->s[s57].z_pick_up) == 1, "CC 21: the next stroke is an upstroke");
      midi(0x80, 57, 0); render_ms(30); midi(0x90, 57, 100); render_ms(5); for (int s = 0; s < 6; s++) if (h->s[s].note == 57) s57 = s;
      check((h->s[s57].ev_active ? h->s[s57].ev_up : (int)*h->s[s57].z_pick_up) == 0, "... and only the next one");
      midi(0x80, 57, 0); render_ms(30);
      midi(0xB0, 27, 1); midi(0x90, 52, 100); render_ms(20); check(h->s[0].note == 52, "CC 27: force string 1 (low E) for the next note");
      midi(0x80, 52, 0); render_ms(30);
      api->set_param(inst, "legato", "0");          /* so only the CC can make it legato */
      midi(0x90, 69, 100); render_ms(80); int sl = h->last_string; uint64_t on0 = h->s[sl].onset;
      midi(0xB0, 28, 127); midi(0x90, 71, 100); render_ms(40);
      check(sl >= 0 && h->s[sl].note == 71 && h->s[sl].onset == on0, "CC 28: the next note is fretted on the sounding string, not picked");
      midi(0x80, 71, 0); midi(0x80, 69, 0); render_ms(300); api->set_param(inst, "legato", "1");
      midi(0xB0, 31, 127); midi(0x90, 64, 100); render_ms(20); int s64 = h->last_string;
      check(s64 >= 0 && h->s[s64].note_dead == 1.0f, "CC 31: the note after it is a dead note");
      midi(0x80, 64, 0); render_ms(300); midi(0x90, 64, 100); render_ms(20);
      check(h->s[h->last_string].note_dead == 0.0f, "... and the one after that is not");
      midi(0x80, 64, 0); render_ms(300);
      midi(0xB0, 24, 30); midi(0x90, 64, 100); render_ms(30); int s2 = h->last_string; render_ms(60);
      check(*h->s[s2].z_gate == 0.0f, "CC 24: the next note is choked (60 ms) with the key held");
      midi(0x80, 64, 0); render_ms(30);
      midi(0x90, 60, 100); midi(0x90, 64, 100); midi(0x90, 67, 100); render_ms(60); int last = h->last_string, other = -1;
      for (int s = 0; s < 6; s++) if (h->s[s].note >= 0 && s != last) other = s;
      midi(0xB0, 30, 127); render_ms(10);
      check(*h->s[last].z_pitchwheel > 0.9f && fabsf(*h->s[other].z_pitchwheel) < 1e-6f, "CC 30 bends only the last-picked string of a chord");
      midi(0xB0, 30, 64); }
    { /* CC 102 is per note: a muted chug and an open accent in the same instant */
      fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "strum", "0"); api->set_param(inst, "legato", "0"); render_ms(20);
      midi(0xB0, 102, 80); midi(0x90, 40, 100); midi(0xB0, 102, 0); midi(0x90, 64, 120); render_ms(20);
      check(fabsf(h->s[0].note_mute - 80 / 127.0f) < 1e-3f && h->s[5].note_mute == 0.0f, "CC 102: each note-on takes the mute sent before it");
      check(fabsf(*h->s[0].z_mute - 80 / 127.0f) < 1e-3f && *h->s[5].z_mute == 0.0f, "... and the strings are muted that way");
      midi(0x80, 40, 0); midi(0x80, 64, 0); render_ms(30); midi(0x90, 40, 100); render_ms(20);
      check(h->s[0].note_mute == 0.0f, "CC 102 is spent after its block: the next note is open");
      midi(0x80, 40, 0); render_ms(30);
      midi(0x90, 45, 100); midi(0xB0, 102, 90); render_ms(20); midi(0x90, 47, 100); render_ms(20);
      int s47 = -1; for (int s = 0; s < 6; s++) if (h->s[s].note == 47) s47 = s;
      check(s47 >= 0 && h->s[s47].note_mute > 0.6f, "a CC 102 sent AFTER the last note-on of a block waits for the next note");
      for (int n : {45, 47}) midi(0x80, n, 0); render_ms(30);
      api->set_param(inst, "mute", "1"); api->set_param(inst, "mute_dep", "50"); midi(0xB0, 102, 100); midi(0x90, 52, 100); render_ms(20);
      check(fabsf(*h->s[h->last_string].z_mute - 100 / 127.0f) < 1e-3f, "Palm Mute on and a deeper per-note mute: the heavier wins"); }
    { /* CC 103: a harmonized line hammers on, harmony and all, and pulls off back */
      fresh(); hatchet_t *h = (hatchet_t *)inst; render_ms(20);
      midi(0x90, 69, 100); midi(0x90, 72, 100); render_ms(150);
      int sA = -1, sC = -1; for (int s = 0; s < 6; s++) { if (h->s[s].note == 69) sA = s; if (h->s[s].note == 72) sC = s; }
      uint64_t oA = h->s[sA].onset, oC = h->s[sC].onset;
      midi(0xB0, 103, 69); midi(0x90, 71, 100); midi(0xB0, 103, 72); midi(0x90, 74, 100); render_ms(80);
      check(sA >= 0 && sC >= 0 && h->s[sA].note == 71 && h->s[sC].note == 74 && h->s[sA].onset == oA && h->s[sC].onset == oC,
            "CC 103: B4 over D5 is fretted from A4 over C5, nothing re-picked");
      check(*h->s[sA].z_glide_ms < 1.0f, "... a two-fret step is a hammer, not a slide");
      midi(0x80, 71, 0); midi(0x80, 74, 0); render_ms(60);
      check(h->s[sA].note == 69 && h->s[sC].note == 72, "... and letting go pulls off back, harmony too");
      midi(0xB0, 103, 69); midi(0x90, 71, 100); midi(0xB0, 103, 72); midi(0x90, 74, 100); midi(0x80, 69, 0); midi(0x80, 72, 0); render_ms(40);
      check(h->s[sA].note == 71 && h->s[sC].note == 74 && h->s[sA].onset == oA, "CC 103 with the old notes let go in the same instant: still a hammer-on");
      midi(0x80, 71, 0); midi(0x80, 74, 0); render_ms(60); check(held_count(h) == 0, "... and letting go of the new ones ends it");
      midi(0x90, 69, 100); midi(0x90, 72, 100); render_ms(150);
      midi(0xB0, 103, 50); midi(0x90, 52, 100); render_ms(40);
      int picked = 0; for (int s = 0; s < 6; s++) if (h->s[s].note == 52) picked = 1;
      check(picked, "CC 103 naming a note that is not sounding: the note is simply picked");
      midi(0x80, 52, 0); midi(0x80, 69, 0); midi(0x80, 72, 0); render_ms(60); check(held_count(h) == 0, "letting go releases everything"); }
    { /* feel overrides: change what Hatchet does, never what it saves */
      fresh(); hatchet_t *h = (hatchet_t *)inst; render_ms(20);
      midi(0xB0, 107, 127); midi(0xB0, 106, 64); midi(0xB0, 22, 64);
      char b2[64]; api->get_param(inst, "ring", b2, sizeof b2);
      check(val(h, "ring") > 99 && atoi(b2) == 100, "CC 107 overrides Ring, and Ring reads what it plays (100)");
      check(fabsf(val(h, "roll") - 75.6f) < 0.5f && on(h, "mute") && fabsf(val(h, "mute_dep") - 50.4f) < 0.5f, "CC 106 Roll and CC 22 Palm Mute are overrides too");
      check(*h->s[0].zones.find("Ring") > 99, "... and the string model gets the override");
      char st[4096]; api->get_param(inst, "state", st, sizeof st);
      check(strstr(st, "\"ring\":0.0") != NULL && strstr(st, "\"mute\":0.0") != NULL, "an override is not saved");
      api->set_param(inst, "ring", "30"); check(fabsf(val(h, "ring") - 30) < 0.01f, "turning Ring yourself takes it back from the override");
      check(fabsf(val(h, "roll") - 75.6f) < 0.5f, "... the other overrides stay");
      midi(0xB0, 119, 0); check(val(h, "roll") == 0 && !on(h, "mute"), "CC 119 clears every override"); }
    { /* the instrument as overrides: a PLAYER preset sets the whole guitar */
      fresh(); hatchet_t *h = (hatchet_t *)inst; char b3[64];
      midi(0xB0, 20, 8); midi(0xB0, 105, 64); midi(0xB0, 118, 127);
      api->get_param(inst, "pickup", b3, sizeof b3); int pk = atoi(b3); api->get_param(inst, "tone", b3, sizeof b3);
      check(pk == 8 && fabsf(atof(b3) - 50.4f) < 0.5f && val(h, "strike") > 99, "CC 20 / 105 / 118 set Pickup (P90 Bridge), Tone and Pick Hard, shown on Hatchet's knobs");
      char st[4096]; api->get_param(inst, "state", st, sizeof st);
      check(strstr(st, "\"pickup\":4.0") != NULL, "... as overrides: the saved Pickup is still yours"); }
    { /* Vel Bite: a harder hit is a harder pick */
      fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "vel_bite", "60"); api->set_param(inst, "legato", "0");
      const int si = param_index("strike");
      midi(0xB0, 27, 1); midi(0x90, 40, 127); render_ms(30); float hard = *h->s[0].zone[si];
      midi(0x80, 40, 0); render_ms(200); midi(0xB0, 27, 1); midi(0x90, 40, 30); render_ms(30); float soft = *h->s[0].zone[si];
      printf("      (Vel Bite 60: pick hardness %.0f at velocity 127, %.0f at 30; the knob is at 50)\n", hard, soft);
      check(hard > 70 && soft < 30, "Vel Bite: velocity moves pick hardness, per pick");
      midi(0xB0, 63, 0); midi(0x80, 40, 0); render_ms(200); midi(0xB0, 27, 1); midi(0x90, 40, 127); render_ms(30);
      check(fabsf(*h->s[0].zone[si] - 50) < 0.5f, "CC 63 overrides Vel Bite (0: velocity leaves the pick alone)"); }
    { /* finger squeak: a slide on a WOUND string scrapes; a plain string does not */
      auto hf_during_slide = [&](int from, int to, int string, bool slide) {
          fresh(); api->set_param(inst, "loose", "0"); api->set_param(inst, "legato", "0"); render_ms(20);
          midi(0xB0, 27, (uint8_t)string); midi(0x90, (uint8_t)from, 110); render_ms(150);
          size_t m0 = pcm.size();
          if (slide) { midi(0xB0, 28, 127); midi(0x90, (uint8_t)to, 100); }
          render_ms(120);
          double e = 0; size_t n = 0; for (size_t i = m0 + 2; i < pcm.size(); i += 2) { double d = (double)pcm[i] - 2.0 * pcm[i - 2] + (i >= m0 + 4 ? pcm[i - 4] : 0); e += d * d; n++; }
          return 10 * log10(e / (n + 1) + 1e-9); };
      double woundSlide = hf_during_slide(45, 52, 2, true), woundHeld = hf_during_slide(45, 52, 2, false);
      double plainSlide = hf_during_slide(64, 71, 6, true), plainHeld = hf_during_slide(64, 71, 6, false);
      printf("      (top-end energy, slide minus held: wound A string %+.1f dB, plain high E %+.1f dB)\n", woundSlide - woundHeld, plainSlide - plainHeld);
      check(woundSlide - woundHeld > (plainSlide - plainHeld) + 3, "finger squeak: a slide on a wound string adds a scrape a plain string does not"); }
    { /* vibrato: on a held lead note or a held double-stop, never a chord */
      fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "vib", "40"); api->set_param(inst, "vib_dly", "100"); render_ms(20);
      auto wobble = [&](int s) { float lo = 1, hi = -1; for (int i = 0; i < 60; i++) { render_ms(3); float w = *h->s[s].z_pitchwheel; lo = fminf(lo, w); hi = fmaxf(hi, w); } return hi - lo; };
      midi(0x90, 69, 100); midi(0x90, 72, 100); render_ms(500);
      int sA = -1, sC = -1; for (int s = 0; s < 6; s++) { if (h->s[s].note == 69) sA = s; if (h->s[s].note == 72) sC = s; }
      check(wobble(sA) > 0.05f && wobble(sC) > 0.05f, "Vibrato: both notes of a held double-stop waver");
      midi(0x90, 76, 100); render_ms(500);
      check(wobble(sA) < 1e-6f, "Vibrato: three held notes are a chord, and stay still"); }
    { /* bends: the pitch wheel bends a double-stop together, and only the last string of a chord */
      fresh(); hatchet_t *h = (hatchet_t *)inst; render_ms(20);
      midi(0x90, 69, 100); midi(0x90, 72, 100); render_ms(100); midi(0xE0, 0, 0x60); render_ms(10);
      int bent = 0; for (int s = 0; s < 6; s++) if (*h->s[s].z_pitchwheel > 0.4f) bent++;
      check(bent == 2, "the pitch wheel bends both strings of a double-stop");
      midi(0xE0, 0, 0x40); }

    /* ---- bends and slides ---- */
    { fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "ring", "100"); render_ms(20);
      for (int n : {43, 47, 50, 55, 59, 67}) midi(0x90, n, 100); render_ms(200);
      int last = h->last_string; midi(0xE0, 0, 0x60); render_ms(20);
      bool only = *h->s[last].z_pitchwheel > 0.4f; for (int s = 0; s < 6; s++) if (s != last && fabsf(*h->s[s].z_pitchwheel) > 1e-6f) only = false;
      check(only, "the pitch wheel bends the string picked last of a chord; the rest rings on at pitch");
      api->set_param(inst, "bend_to", "All Strings"); render_ms(20);
      bool all = true; for (int s = 0; s < 6; s++) if (*h->s[s].z_pitchwheel < 0.4f) all = false;
      check(all, "Bend: All Strings bends every string, keyboard-style");
      midi(0xE0, 0, 0x40); }
    { fresh(); hatchet_t *h = (hatchet_t *)inst; api->set_param(inst, "loose", "0"); api->set_param(inst, "legato", "1"); render_ms(20);
      midi(0x90, 69, 110); render_ms(300); size_t m0 = pcm.size(); midi(0x90, 76, 100); render_ms(200);
      int s = -1; for (int i = 0; i < 6; i++) if (h->s[i].note == 76) s = i;
      check(s >= 0 && *h->s[s].z_glide_ms > 10.0f, "a legato jump of seven frets is a slide, at an even pace per fret");
      /* the pitch, by autocorrelation, at points through the slide (it starts at m0) */
      auto pitch = [&](double t_ms) { size_t a0 = m0 + (size_t)(t_ms * 44.1) * 2; int N = 600; double best = -1e30; int bl = 0;
          for (int lag = 44100 / 800; lag <= 44100 / 400; lag++) { double s2 = 0; for (int i = 0; i < N; i++) s2 += (double)pcm[a0 + 2 * i] * pcm[a0 + 2 * (i + lag)];
              if (s2 > best) { best = s2; bl = lag; } }
          return 69.0 + 12.0 * log2(44100.0 / bl / 440.0); };
      double p20 = pitch(20), p60 = pitch(60), p100 = pitch(100), p180 = pitch(180);
      printf("      (slide pitch at 20/60/100/180 ms: %.1f %.1f %.1f %.1f)\n", p20, p60, p100, p180);
      check(p20 < 72 && p60 > p20 && p100 > p60 && fabs(p180 - 76) < 0.3, "... and it climbs through the frets instead of arriving at once"); }

    /* sleeping strings: a free string that has gone quiet is not computed */
    { fresh(); hatchet_t *h = (hatchet_t *)inst; int asleep = 0;
      for (int s = 0; s < HATCHET_STRINGS; s++) asleep += h->s[s].asleep;
      check(asleep == 6, "every string starts asleep");
      midi(0x90, 52, 100); render_ms(100); check(!h->s[2].asleep && h->s[0].asleep, "picking one string wakes only that string");
      midi(0x80, 52, 0); render_ms(1500); check(h->s[2].asleep, "a released string goes back to sleep once it is silent");
      api->set_param(inst, "ring", "100"); midi(0x90, 52, 100); render_ms(100); midi(0x80, 52, 0); render_ms(1500);
      check(!h->s[2].asleep, "with Ring up a released string keeps ringing, so it stays awake"); }
    { /* asleep vs never-asleep must be the same instrument: same level within the pick-to-pick spread */
      double lv[2];
      for (int k = 0; k < 2; k++) { fresh(); api->set_param(inst, "loose", "0"); if (k) api->set_param(inst, "_no_sleep", "1");
          render_ms(300); double e = 0;
          for (int rep = 0; rep < 12; rep++) { midi(0x90, 57, 100); size_t m0 = pcm.size(); render_ms(400); e += rms(m0) * rms(m0); midi(0x80, 57, 0); render_ms(900 + rep * 7); }
          lv[k] = 10 * log10(e / 12); }
      printf("      (mean level sleeping %.1f dB, never sleeping %.1f dB)\n", lv[0], lv[1]);
      check(fabs(lv[0] - lv[1]) < 1.5, "a note on a woken string is as loud as on one that never slept"); }

    /* With Loose at 0 a pick is REPEATABLE: the same note at the same velocity is the same level
     * whenever it is picked. It used to vary by up to 17 dB with the instant of the pick. And the
     * neck is roughly even: the top frets were 20 dB down while the string was being picked damped. */
    { double lo_all = 1e9, hi_all = -1e9; bool repeatable = true;
      for (int note : {40, 52, 64, 74, 81, 88}) {
          fresh(); api->set_param(inst, "loose", "0"); api->set_param(inst, "stroke", "Down Only");   /* up- and downstrokes differ on purpose */
          if (getenv("NOISE0")) api->set_param(inst, "noise", "0");
          api->set_param(inst, "pickup", "HB Bridge");   /* a NECK pickup really does fade at the top frets: it sits under the 24th */
          double lo = 1e9, hi = -1e9;
          for (int rep = 0; rep < 10; rep++) { midi(0x90, note, 110); render_ms(100); size_t m0 = pcm.size(); render_ms(400);
              double db = 20 * log10(rms(m0) + 1e-9); lo = fmin(lo, db); hi = fmax(hi, db); midi(0x80, note, 0); render_ms(700 + rep * 13); }
          if (hi - lo > 0.5) repeatable = false;
          if (getenv("SPREAD")) printf("      note %d: picks %.2f dB apart\n", note, hi - lo);
          lo_all = fmin(lo_all, hi); hi_all = fmax(hi_all, hi); }
      check(repeatable, "Loose 0: ten picks of one note are within 0.5 dB of each other, at six places on the neck");
      printf("      (loudest and quietest of those six notes are %.1f dB apart)\n", hi_all - lo_all);
      /* 6, not 5: since 2026-10-14 a fretted note loses a little more than an open string (the fingertip) */
      check(hi_all - lo_all < 6.0, "the neck is even on the bridge pickup: low E to the 24th fret within 6 dB"); }
    { fresh(); api->set_param(inst, "ring", "100"); int clipped = 0; const int E6[6] = {40, 47, 52, 56, 59, 64};
      for (int rep = 0; rep < 10; rep++) { for (int i = 0; i < 6; i++) midi(0x90, E6[i], 127); size_t m0 = pcm.size(); render_ms(300);
          for (size_t i = m0; i < pcm.size(); i += 2) if (pcm[i] > 32700 || pcm[i] < -32700) clipped++;
          for (int i = 0; i < 6; i++) midi(0x80, E6[i], 0); }
      check(clipped == 0, "six strings picked at once at velocity 127 do not clip"); }

    /* state round trip */
    fresh(); api->set_param(inst, "pickup", "7"); api->set_param(inst, "tone", "33");
    char st[2048]; api->get_param(inst, "state", st, sizeof st);
    fresh(); api->set_param(inst, "state", st); api->get_param(inst, "pickup", b, sizeof b); check(atoi(b) == 7, "state restores the pickup");
    api->get_param(inst, "tone", b, sizeof b); check(atoi(b) == 33, "state restores tone");
    check(api->get_param(inst, "nope", b, sizeof b) < 0, "an unknown key reads back negative");
    char big[8192]; int n = api->get_param(inst, "chain_params", big, sizeof big); check(n > 0 && big[n - 1] == ']', "chain_params is complete");

    /* presets: Hatchet's own, for playing it without PLAYER */
    { fresh(); hatchet_t *h = (hatchet_t *)inst; int same = 1;
      for (int i = 0; i < HATCHET_PARAM_COUNT; i++) if (h->value[i] != PARAMS[i].def) same = 0;
      check(same, "a new Hatchet is preset 0, which is Hatchet's defaults");
      api->get_param(inst, "preset_name", b, sizeof b); check(!strcmp(b, "Standard"), "preset 0 is called Standard");
      api->get_param(inst, "preset_count", b, sizeof b); check(atoi(b) == HATCHET_FACTORY_COUNT && HATCHET_FACTORY_COUNT >= 10, "preset_count serves the bank");
      int jazz = -1, chug = -1;
      for (int p = 0; p < HATCHET_FACTORY_COUNT; p++) {
          if (!strcmp(HATCHET_FACTORY[p].name, "Jazz Box")) jazz = p;
          if (!strcmp(HATCHET_FACTORY[p].name, "Chug")) chug = p; }
      char v[8]; snprintf(v, sizeof v, "%d", jazz);
      api->set_param(inst, "pw_range", "7"); api->set_param(inst, "ring", "90");
      api->set_param(inst, "preset", v);
      api->get_param(inst, "pickup", b, sizeof b); check(atoi(b) == 7, "Jazz Box sets the pickup (HB Neck)");
      api->get_param(inst, "ring", b, sizeof b); check(atof(b) == 0.0, "a setting the preset does not name goes back to its default");
      api->get_param(inst, "pw_range", b, sizeof b); check(atof(b) == 7.0, "a preset leaves the MIDI page alone");
      api->get_param(inst, "preset_name", b, sizeof b); check(!strcmp(b, "Jazz Box"), "preset_name follows");
      api->set_param(inst, "tone", "12"); api->get_param(inst, "state", st, sizeof st);
      fresh(); api->set_param(inst, "state", st);
      api->get_param(inst, "preset_name", b, sizeof b); api->get_param(inst, "tone", v, sizeof v);
      check(!strcmp(b, "Jazz Box") && atoi(v) == 12, "state keeps the preset and the edit made after it");
      snprintf(v, sizeof v, "%d", chug); fresh(); api->set_param(inst, "preset", v);
      api->get_param(inst, "mute", b, sizeof b); check(atoi(b) == 1, "Chug palm-mutes");
      /* every preset plays: audible, never clipping */
      int ok = 1;
      for (int p = 0; p < HATCHET_FACTORY_COUNT; p++) {
          fresh(); snprintf(v, sizeof v, "%d", p); api->set_param(inst, "preset", v); render_ms(20);
          size_t mark = pcm.size(); for (int i = 0; i < 6; i++) midi(0x90, E[i], 110); render_ms(800);
          double r = rms(mark); int peak = 0; for (size_t i = mark; i < pcm.size(); i++) peak = abs(pcm[i]) > peak ? abs(pcm[i]) : peak;
          printf("      %-16s rms %.3f peak %.2f\n", HATCHET_FACTORY[p].name, r, peak / 32768.0);
          if (r < 0.01 || peak >= 32767) ok = 0; }
      check(ok, "every preset is audible on an E chord and does not clip"); }

    { /* live_strings: which string plays what is the wrapper's, and it says so */
      fresh(); char j[2048];
      api->get_param(inst, "live_strings", j, sizeof j);
      check(strstr(j, "[-1,-1,-1.000") == j + strlen("{\"h\":0,\"ls\":-1,\"s\":["), "live_strings: nothing played yet");
      api->set_param(inst, "loose", "0"); api->set_param(inst, "pickpos", "40");
      for (int i = 0; i < 6; i++) midi(0x90, E[i], 100);
      render_ms(300);
      int n = api->get_param(inst, "live_strings", j, sizeof j);
      check(n > 0 && n < (int)sizeof j, "live_strings: answers in one buffer");
      const char *p = strstr(j, "\"s\":[") + 5; bool keys = true, ring = true, pick = true;
      for (int s = 0; s < 6; s++) {
          float k, k0, kt, gm, l, u, b, pk, m, d, t; int f;
          if (sscanf(p, "[%f,%f,%f,%f,%d,%f,%f,%f,%f,%f,%f,%f]", &k, &k0, &kt, &gm, &f, &l, &u, &b, &pk, &m, &d, &t) != 12) { keys = false; break; }
          if ((int)k != E[s] || !(f & 1) || !(f & 8)) keys = false;
          if (l < 1e-3 || t <= 0.2f || t > 0.31f) ring = false;
          if (fabsf(pk - (0.07f + 0.23f * 0.40f)) > 1e-3) pick = false;
          p = strchr(p, ']') + 2;
      }
      check(keys, "live_strings: the E chord, low E first, each string fretted and held");
      check(ring, "live_strings: each string's level and the time since its pick");
      check(pick, "live_strings: the pick point is guitar.dsp's (Loose 0: no variation)");
      api->set_param(inst, "legato", "1"); for (int i = 0; i < 6; i++) midi(0x80, E[i], 0); render_ms(300);
      midi(0x90, 57, 100); render_ms(200); midi(0x90, 59, 100); render_ms(20);   /* A3, then B3 hammered on */
      hatchet_t *h = (hatchet_t *)inst; int s = h->last_string;
      api->get_param(inst, "live_strings", j, sizeof j);
      p = strstr(j, "\"s\":[") + 5; for (int i = 0; i < s; i++) p = strchr(p, ']') + 2;
      float k, k0, kt, gm; sscanf(p, "[%f,%f,%f,%f", &k, &k0, &kt, &gm);
      check((int)k == 59 && (int)k0 == 57 && kt < 0.05f && gm > 0.0f, "live_strings: a hammer-on says where it came from"); }

    /* cost: six strings, worst case, all ringing */
    fresh(); api->set_param(inst, "ring", "100"); for (int i = 0; i < 6; i++) midi(0x90, E[i], 110);
    clock_t t0 = clock(); render_ms(20000); double cpu = (double)(clock() - t0) / CLOCKS_PER_SEC;
    printf("six strings: %.0fx realtime on this machine (%.0f us per 128-frame block)\n", 20.0 / cpu, cpu / (20.0 * 44100 / 128) * 1e6);
    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
