#include "station.h"
#include "kit_math.h"
#include "presets.h"
#include "fastmath.h"
#include <math.h>
#include <string.h>

KitPattern station_preset(void)
{
    Sequencer seq;
    seq_init(&seq);
    KitPattern pattern;
    memcpy(pattern.hits, seq.hits, sizeof(pattern.hits));
    memcpy(pattern.accents, seq.accents, sizeof(pattern.accents));
    pattern.bpm = seq.bpm;
    return pattern;
}

enum { LANE_RAMP = 64 };

void station_init(Station *s)
{
    kit_init(&s->kit);
    seq_init(&s->clock);
    drum_bus_init(&s->bus);
    drum_bus_tempo(&s->bus, (float)s->clock.bpm);
    s->last_l = s->last_r = s->fade_l = s->fade_r = 0;
    s->fade_left = s->has_rendered = 0;
    s->comp_gr_db = s->limiter_gr_db = 0;
    s->mix = bus_default_mix();
    s->mix.dry_only = 1;
    memset(s->lfo, 0, sizeof(s->lfo));
    memset(s->shape_a, 0, sizeof s->shape_a); memset(s->shape_gain, 0, sizeof s->shape_gain);
    memset(s->shape_out, 0, sizeof s->shape_out); memset(s->shape_z, 0, sizeof s->shape_z);
    memset(s->shape_x1, 0, sizeof s->shape_x1); memset(s->shape_mode, 0, sizeof s->shape_mode);
    memset(s->shape_drive, 0, sizeof s->shape_drive);
    s->mute_mask = 0;
    for (unsigned i = 0; i < KIT_PADS; ++i) {
        s->lane_level[i] = LANE_RAMP;
        s->recipe_gain[i] = s->strike_gain[i] = 1.f;
    }
    const KitPatch patch = kit_default_patch();
    for (unsigned i = 0; i < KIT_PADS; ++i) s->patch[i] = patch;
}

void station_set_patches(Station *s, const KitPatch patches[11])
{
    memcpy(s->patch, patches, sizeof(s->patch));
}

void station_set_pattern(Station *s, const KitPattern *pattern)
{
    memcpy(s->clock.hits, pattern->hits, sizeof(pattern->hits));
    for (unsigned i = 0; i < KIT_PADS; ++i)
        s->clock.accents[i] = pattern->hits[i] & pattern->accents[i];
    if (pattern->bpm != s->clock.bpm) {
        seq_set_tempo(&s->clock, pattern->bpm);
        drum_bus_tempo(&s->bus, (float)s->clock.bpm);
    }
}

enum { MIX_CHANGE_FRAMES = 64 };

/* Pad sends only reach the returns, so in Dry they are inactive controls. */
static int same_dry_pads(const BusPad *a, const BusPad *b)
{
    for (unsigned p = 0; p < BUS_PADS; ++p)
        if (a[p].level != b[p].level || a[p].pan != b[p].pan) return 0;
    return 1;
}

void station_set_mix(Station *s, const BusMix *mix)
{
    if (memcmp(&s->mix, mix, sizeof(*mix)) == 0) return;
    /* Hardware edits to the inactive chain leave the dry PCM continuous. */
    int bypassed_controls = s->mix.dry_only && mix->dry_only &&
        s->mix.bus.level == mix->bus.level && s->mix.bus.pan == mix->bus.pan &&
        s->mix.bus.reverb_send == mix->bus.reverb_send && s->mix.bus.delay_send == mix->bus.delay_send &&
        same_dry_pads(s->mix.pad, mix->pad);
    if (s->has_rendered && !bypassed_controls) {
        s->fade_l = s->last_l;
        s->fade_r = s->last_r;
        s->fade_left = MIX_CHANGE_FRAMES;
    }
    s->mix = *mix;
}

void station_set_bypass(Station *s, int bypass)
{
    BusMix mix = s->mix;
    mix.dry_only = !!bypass;
    station_set_mix(s, &mix);
}
void station_start(Station *s)
{
    seq_start(&s->clock);
    for (unsigned i = 0; i < STATION_LFOS; ++i) if (s->lfo[i].sync)
        s->lfo[i].phase = s->lfo[i].remainder = 0;
}
void station_stop(Station *s) { seq_stop(&s->clock); }
void station_lfo(Station *s, int slot, int lane, int wave, int sync, int rate, int depth)
{
    if ((unsigned)slot >= STATION_LFOS || (unsigned)lane > KIT_PADS ||
        (unsigned)wave > 2 || (unsigned)depth > 100 ||
        (sync ? (unsigned)rate >= 7 : (rate < 5 || rate > 1200))) return;
    StationLFO *l = &s->lfo[slot];
    if (l->sync != (unsigned)!!sync) l->remainder = 0;
    if (l->lane != (unsigned)lane) l->param = 0;
    l->lane = lane; l->wave = wave; l->sync = !!sync; l->rate = rate; l->depth = depth;
}
void station_lfo_param(Station *s, int slot, int param)
{
    if ((unsigned)slot >= STATION_LFOS || param < 0) return;
    StationLFO *l = &s->lfo[slot];
    if (param && (!l->lane || param > kit_param_count((int)l->lane))) return;
    l->param = (unsigned)param;
}
void station_level(Station *s, int pad, float level)
{
    if (pad < 1 || pad > KIT_PADS || !(level >= 0)) return;
    BusMix mix = s->mix;
    mix.pad[pad-1].level = level > 1 ? 1 : level;
    station_set_mix(s, &mix);
}
void station_pan(Station *s, int pad, float pan)
{
    if (pad < 1 || pad > KIT_PADS || !(pan >= -1.f && pan <= 1.f)) return;
    BusMix mix = s->mix;
    mix.pad[pad-1].pan = pan;
    station_set_mix(s, &mix);
}
void station_send(Station *s, int pad, int which, float amount)
{
    if (pad < 1 || pad > KIT_PADS || (unsigned)which > 1 || !(amount >= 0)) return;
    BusMix mix = s->mix;
    if (amount > 1) amount = 1;
    if (which) mix.pad[pad-1].delay = amount;
    else mix.pad[pad-1].reverb = amount;
    station_set_mix(s, &mix);
}
static float lfo_wave(const StationLFO *l)
{
    if (l->wave == 1) {
        const float t = (float)(l->phase >> 8) * (1.0f/16777216.0f);
        return 1.0f - 4.0f * (t < .5f ? .5f-t : t-.5f);
    }
    float wave = kit_sine(l->phase);
    if (l->wave == 2) wave = 2.0f*kit_unit(.5f+2.0f*wave)-1.0f;
    return wave;
}

/* Common denominator in each clock mode. A sample-rate phase increment and a
 * retained fractional remainder avoid drift even at awkward BPMs. */
static void render_lfo(StationLFO *l, int bpm, float *lanes[KIT_PADS], unsigned span)
{
    static const unsigned cycles_per_8_beats[7] = {1,2,4,8,16,32,64};
    const unsigned den = KIT_RATE * (l->sync ? 480u : 100u);
    const uint64_t num = (uint64_t)(l->sync ? bpm * cycles_per_8_beats[l->rate] : l->rate) << 32;
    const uint32_t inc = (uint32_t)(num / den), rem = (uint32_t)(num % den);
    unsigned active = l->depth && l->lane && !l->param;
    if (!active) for (unsigned p=0; p<KIT_PADS; ++p) active |= l->offset[p] != 0;
    if (!active) {
        uint64_t advance = l->remainder + (uint64_t)rem * span;
        l->phase += inc*span + (uint32_t)(advance / den);
        l->remainder = advance % den;
        return;
    }
    const float depth = l->depth * .01f;
    for (unsigned i=0; i<span; ++i) {
        const float value = l->param ? 0 : depth * (.5f + .5f * lfo_wave(l));
        for (unsigned p=0; p<KIT_PADS; ++p) {
            const float target = p+1 == l->lane ? value : 0;
            float level = l->offset[p];
            if (level < target) level = target-level < .015625f ? target : level+.015625f;
            else if (level > target) level = level-target < .015625f ? target : level-.015625f;
            l->offset[p]=level;
            if (level && lanes[p]) lanes[p][i] *= 1.0f-level;
        }
        l->phase += inc;
        l->remainder += rem;
        if (l->remainder >= den) { l->remainder -= den; ++l->phase; }
    }
}
void station_mute(Station *s, int pad, int muted)
{
    if (pad < 1 || pad > KIT_PADS) return;
    unsigned bit = 1u << (pad - 1);
    if (muted) s->mute_mask |= bit;
    else s->mute_mask &= ~bit;
}
void station_hit(Station *s, int pad, float velocity, const KitPatch *patch)
{
    kit_hit(&s->kit, pad, velocity, patch);
}
/* Tone and Drive are read when the pad strikes, like the voice controls.
   Coefficients are worked out here so the render loop stays cheap. */
static void capture_shaping(Station *s, int pad, const KitPatch *patch)
{
    const unsigned i = (unsigned)pad - 1;
    const float tone = patch->tone[i], drive = patch->drive[i];
    if (tone < 0.f) {          /* low-pass 18 kHz -> 250 Hz */
        const float hz = 18000.f * powf(250.f/18000.f, tone < -1.f ? 1.f : -tone);
        s->shape_mode[i] = -1; s->shape_a[i] = 1.f - expf(-6.2831853f*hz/(float)KIT_RATE);
    } else if (tone > 0.f) {   /* high-pass 20 Hz -> 2.5 kHz */
        const float hz = 20.f * powf(2500.f/20.f, tone > 1.f ? 1.f : tone);
        s->shape_mode[i] = 1; s->shape_a[i] = expf(-6.2831853f*hz/(float)KIT_RATE);
    } else s->shape_mode[i] = 0;
    if (drive > 0.f) {
        const float d = drive > 1.f ? 1.f : drive;
        s->shape_drive[i] = 1; s->shape_gain[i] = 1.f + 9.f*d; s->shape_out[i] = 1.f / powf(s->shape_gain[i], .6f);
    } else s->shape_drive[i] = 0;
}
static void render_shaping(Station *s, float *lanes[KIT_PADS], unsigned span)
{
    for (unsigned p = 0; p < KIT_PADS; ++p) {
        float *x = lanes[p];
        if (!x) { s->shape_z[p] = s->shape_x1[p] = 0; continue; }
        const int mode = s->shape_mode[p];
        if (mode < 0) {
            float z = s->shape_z[p]; const float a = s->shape_a[p];
            for (unsigned n = 0; n < span; ++n) { z += a*(x[n]-z); x[n] = z; }
            s->shape_z[p] = z;
        } else if (mode > 0) {
            float y = s->shape_z[p], x1 = s->shape_x1[p]; const float a = s->shape_a[p];
            for (unsigned n = 0; n < span; ++n) { const float in = x[n]; y = a*(y + in - x1); x1 = in; x[n] = y; }
            s->shape_z[p] = y; s->shape_x1[p] = x1;
        }
        if (s->shape_drive[p]) {
            const float g = s->shape_gain[p], o = s->shape_out[p];
            for (unsigned n = 0; n < span; ++n) x[n] = o * fm_tanhf(g * x[n]);
        }
    }
}

/* A parameter LFO is sampled when the pad strikes: the swing is centred on the
   stored value, reaching half the parameter's range either way at 100% depth.
   Sounding voices keep the values they started with. */
void station_trigger(Station *s, int pad, float velocity)
{
    if (pad < 1 || pad > KIT_PADS) return;
    const KitPatch *patch = &s->patch[pad-1];
    KitPatch shifted;
    int changed = 0;
    for (unsigned j = 0; j < STATION_LFOS; ++j) {
        const StationLFO *l = &s->lfo[j];
        if (!l->param || !l->depth || l->lane != (unsigned)pad) continue;
        const int k = (int)l->param - 1;
        const KitParamSpec *spec = kit_param_spec(pad, k);
        if (!spec || kit_param_option(pad, k, spec->min_tick)) continue;
        if (!changed) { shifted = *patch; changed = 1; }
        const float swing = .005f * (float)l->depth * (float)(spec->max_tick - spec->min_tick) * lfo_wave(l);
        const int base = kit_param_get(&shifted, pad, k);
        kit_param_set(&shifted, pad, k, base + (int)(swing < 0 ? swing - .5f : swing + .5f));
    }
    s->strike_gain[pad-1] = s->recipe_gain[pad-1];
    capture_shaping(s, pad, changed ? &shifted : patch);
    kit_hit(&s->kit, pad, velocity, changed ? &shifted : patch);
}

void station_render(Station *s, float *left, float *right, unsigned n)
{
    float *lanes[KIT_PADS];
    const float gain = 0.63095734f; /* same -4 dB audition trim on both paths */
    s->comp_gr_db = s->limiter_gr_db = 0;
    while (n) {
        uint16_t hits, accents;
        const unsigned span = seq_span(&s->clock, n < KIT_BLOCK ? n : KIT_BLOCK,
                                       &hits, &accents);
        for (unsigned pad = 0; hits; ++pad, hits >>= 1, accents >>= 1)
            if (hits & 1) station_trigger(s, (int)pad+1,
                                          (s->clock.fill_hit & (1u << pad)) ? s->clock.fill_velocity * (1.0f/127.0f) :
                                          (accents & 1) ? STATION_ACCENT : STATION_VELOCITY);
        kit_render_active_lanes(&s->kit, s->samples, lanes, span);
        render_shaping(s, lanes, span);
        for (unsigned p=0;p<KIT_PADS;++p) {
            const float gain=s->strike_gain[p];
            if (lanes[p] && gain!=1.f)
                for (unsigned i=0;i<span;++i) lanes[p][i]*=gain;
        }
        /* Render triggers and envelopes even while muted. Gate the lane going
           into both dry and sends; existing shared returns ring naturally. */
        for (unsigned pad = 0; pad < KIT_PADS; ++pad) {
            unsigned level = s->lane_level[pad];
            unsigned goal = (s->mute_mask & (1u << pad)) ? 0 : LANE_RAMP;
            if (level == goal) {
                if (!level) lanes[pad] = NULL;
                continue;
            }
            for (unsigned i = 0; i < span; ++i) {
                if (level < goal) ++level;
                else if (level > goal) --level;
                if (lanes[pad]) lanes[pad][i] *= (float)level / (float)LANE_RAMP;
            }
            s->lane_level[pad] = level;
        }
        for (unsigned j = 0; j < STATION_LFOS; ++j) render_lfo(&s->lfo[j], s->clock.bpm, lanes, span);
        drum_bus_render(&s->bus, &s->mix, lanes, left, right, span);
        for (unsigned i = 0; i < span; ++i) {
            left[i] *= gain;
            right[i] *= gain;
        }
        const unsigned transition = s->fade_left < span ? s->fade_left : span;
        for (unsigned i = 0; i < transition; ++i) {
            float t = (float)(MIX_CHANGE_FRAMES - s->fade_left) / (float)MIX_CHANGE_FRAMES;
            left[i] = s->fade_l + t * (left[i] - s->fade_l);
            right[i] = s->fade_r + t * (right[i] - s->fade_r);
            --s->fade_left;
        }
        /* Returns, makeup, output trim and live control transitions must all
           pass this final sample-peak check. The master chain is separate. */
        drum_bus_limit_final(&s->bus, &s->mix, left, right, span);
        if (s->bus.comp_gr_db > s->comp_gr_db) s->comp_gr_db = s->bus.comp_gr_db;
        if (s->bus.limiter_gr_db > s->limiter_gr_db) s->limiter_gr_db = s->bus.limiter_gr_db;
        s->last_l = left[span-1];
        s->last_r = right[span-1];
        s->has_rendered = 1;
        left += span;
        right += span;
        n -= span;
    }
}
