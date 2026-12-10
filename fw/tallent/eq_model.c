#include "eq.h"
/* The EQ settings are a preset's (preset_extras.c).
 *
 * The foreground publishes complete coefficient banks. It rebuilds only the
 * lanes whose effective (CV-modulated) settings changed, samples CV at most
 * every EQ_CV_UPDATE_TICKS, and waits while a bank is pending, so continuous
 * modulation costs a bounded amount of foreground time. The renderer's glide
 * smooths each step. */
#define EQ_CV_ROW_WIDTH 8u
#define EQ_CV_BANK_WIDTH 3u
#define EQ_CV_VOLTS_PER_COUNT (5.0f/32768)
#define EQ_CV_DEADBAND 48            /* counts, about 7 mV: above idle input noise */
#ifdef PROFILE_EQ_EVERY_POLL
#define EQ_CV_UPDATE_TICKS 0u        /* profile hashes: no dependence on instruction count */
#else
#define EQ_CV_UPDATE_TICKS 2u        /* ~2 ms between CV-driven banks */
#endif
static struct eq_value base_used[8], rendered[8];
static signed short cv_held[EQ_CV_INPUTS];
static struct eq_bank banks[2];
struct eq_mailbox_state eq_mailbox;
s32 eq_steps[2][5][5][4];
struct eq_history_group eq_fixed_data[2] __attribute__((aligned(16)));
static u32 force, cv_moved, cv_sampled_at;
void eq_default(struct eq_value *value)
{
    memset(value, 0, sizeof(*value));
    value->frequency[0] = EQ_STEP_150HZ;
    value->frequency[1] = EQ_STEP_1K;
    value->frequency[2] = EQ_STEP_10K;
    for (u32 m = 0; m < EQ_MOD_COUNT; ++m) {
        value->source[m] = EQ_CV_SOURCE_OFF;
        value->amount[m] = EQ_CV_AMOUNT_MAX;
    }
}
/* Other settings were loaded: publish every lane again. */
void eq_changed(void) { force = 1; }
s32 eq_cv_input(s32 source, u32 channel)
{
    if (source < EQ_CV_SOURCE_RELATIVE_FIRST || source > EQ_CV_SOURCE_MAX) return -1;
    return source < 0 ? (s32)((u32)(source - EQ_CV_SOURCE_RELATIVE_FIRST)*EQ_CV_ROW_WIDTH + channel)
        : (s32)((u32)source%EQ_CV_BANK_WIDTH*EQ_CV_ROW_WIDTH + (u32)source/EQ_CV_BANK_WIDTH);
}
s32 eq_cv_counts(s32 source, u32 channel)
{
    s32 input = eq_cv_input(source, channel);
    if (input < 0) return 0;
    return channel < 8 && (ta_hold_on >> channel & 1) ? ((volatile s16 *)ta_cv_counts)[TA_HOLD_ROW(channel) + input] : cv_held[input];
}
static float volts(s32 source, u32 channel) { return eq_cv_counts(source, channel)*EQ_CV_VOLTS_PER_COUNT; }
u32 eq_modulated(const struct eq_value *value)
{
    for (u32 m = 0; m < EQ_MOD_COUNT; ++m)
        if (value->source[m] != EQ_CV_SOURCE_OFF && value->amount[m]) return 1;
    return 0;
}
void eq_modulate(const struct eq_value *value, u32 channel, struct eq_value *out)
{
    *out = *value;
    for (u32 m = 0; m < EQ_MOD_COUNT; ++m) {
        if (value->source[m] == EQ_CV_SOURCE_OFF || !value->amount[m]) continue;
        float amount = value->amount[m]*(1.0f/EQ_CV_AMOUNT_MAX)*volts(value->source[m], channel);
        u32 band = m/2;
        if (m == EQ_MOD_HPF) {
            if (value->hpf) out->hpf = eq_frequency_shift(value->hpf, amount, EQ_HPF_MIN, EQ_HPF_MAX);
        } else if (m%2) {
            s32 gain = value->gain[band] + (s32)(amount*EQ_CV_GAIN_TENTHS_PER_VOLT + (amount < 0 ? -0.5f : 0.5f));
            s32 limit = eq_gain_limit(value, band);
            out->gain[band] = (signed short)(gain < -limit ? -limit : gain > limit ? limit : gain);
        } else {
            s32 step = value->frequency[band] + (s32)(amount*EQ_STEPS_PER_OCTAVE + (amount < 0 ? -0.5f : 0.5f));
            out->frequency[band] = (u16)(step < 0 ? 0 : step > EQ_STEP_MAX ? EQ_STEP_MAX : step);
        }
    }
}
static void sample_cv(void)
{
    u32 now = ta_ticks();
    if ((u32)(now - cv_sampled_at) < EQ_CV_UPDATE_TICKS) return;
    cv_sampled_at = now;
    static u32 hold_seen;
    if (hold_seen != ta_hold_gen) { hold_seen = ta_hold_gen; cv_moved = 1; }
    for (u32 n = 0; n < EQ_CV_INPUTS; ++n) {
        s32 sample = ta_cv_counts[n], delta = sample - cv_held[n];
        if (delta >= EQ_CV_DEADBAND || delta <= -EQ_CV_DEADBAND) { cv_held[n] = (signed short)sample; cv_moved = 1; }
    }
}
static s32 eq_lane_mask(const struct eq_value *v)
{
    return v->on && (v->hpf || v->gain[0] || v->gain[1] || v->gain[2]) ? -1 : 0;
}
/* Every zone's settings of a lane that has zone overrides (the effective
 * ones: CV applied), kept current here so the renderer's zone switch is a
 * pick, not a build. */
static struct eq_value zbase_used[8][ZONES], zrendered[8][ZONES];
static void zone_set(struct eq_zone_set *set, const struct eq_value *v)
{
    s32 row[5][5];
    eq_coefficients(v, row);
    set->mask = eq_lane_mask(v);
    memcpy(set->coefficient, row, sizeof(row));
}
static void eq_zones(struct eq_bank *bank, const struct eq_bank *active, u32 ch, u32 master, u32 full, u32 *changed,
                     u32 *have)
{
    u32 on = ta_zone_eq(master);
    bank->zm[ch] = on ? (u8)(master + 1) : 0;
    if (bank->zm[ch] != (active ? active->zm[ch] : 0)) *changed = 1;
    if (!on) return;
    u32 rebuild = full || !active || active->zm[ch] != bank->zm[ch];
    for (u32 z = 0; z < ZONES; ++z) {
        struct eq_value wanted;
        if (master != ch) {
            wanted = zrendered[master][z];
            ta_eq_right(ch, &wanted);
            if (!rebuild && !memcmp(&wanted, &zrendered[ch][z], sizeof(wanted))) continue;
        } else {
            const struct eq_value *base = ta_eq_zone(master, z);
            if (!rebuild && !memcmp(base, &zbase_used[ch][z], sizeof(*base)) && !(cv_moved && eq_modulated(base))) continue;
            zbase_used[ch][z] = *base;
            eq_modulate(base, master, &wanted);
            wanted.override = 0;
            if (!rebuild && !memcmp(&wanted, &zrendered[ch][z], sizeof(wanted))) continue;
        }
        zrendered[ch][z] = wanted;
        if (!rebuild && !(*have >> ch & 1)) {
            memcpy(bank->zone[ch], active->zone[ch], sizeof(bank->zone[ch]));
            *have |= 1u << ch;
        }
        zone_set(&bank->zone[ch][z], &wanted);
        *changed = 1;
    }
}
static void lane(struct eq_bank *bank, u32 ch, const struct eq_value *v)
{
    s32 row[5][5];
    eq_coefficients(v, row);
    bank->group[ch/4].mask[ch%4] = eq_lane_mask(v);
    for (u32 section = 0; section < 5; ++section)
        for (u32 c = 0; c < 5; ++c) bank->group[ch/4].coefficient[section][c][ch%4] = row[section][c];
}
void eq_foreground_poll(void)
{
    if (eq_mailbox.pending) return;
    sample_cv();
    struct eq_bank *bank = eq_mailbox.active == &banks[0] ? &banks[1] : &banks[0];
    u32 changed = force || !eq_mailbox.active;
    /* Start from the published set; only changed lanes are rebuilt. */
    const u32 full = changed;
    u32 have = 0;
    if (!changed) memcpy(bank, eq_mailbox.active, EQ_BANK_FIXED);
    for (u32 ch = 0; ch < 8; ++ch) {
        u32 master = ch;
        master = ta_master(ch);
        eq_zones(bank, eq_mailbox.active, ch, master, full, &changed, &have);
        u32 rebuild = changed;
        if (master != ch) {
            /* Right follows its master's snapshot so a panel interrupt between
             * lanes cannot briefly publish different stereo coefficients. */
            memset(&base_used[ch], ~0, sizeof(base_used[ch])); /* rebuild if it becomes independent */
            struct eq_value right = rendered[master];
            ta_eq_right(ch, &right);
            if (rebuild || memcmp(&rendered[ch], &right, sizeof(rendered[ch]))) {
                rendered[ch] = right;
                changed = 1;
                lane(bank, ch, &rendered[ch]);
            }
            continue;
        }
        const struct eq_value *base = ta_eq_base(master);
        if (!rebuild && !memcmp(base, &base_used[ch], sizeof(*base)) && !(cv_moved && eq_modulated(base))) continue;
        base_used[ch] = *base;
        struct eq_value wanted;
        eq_modulate(base, master, &wanted);
        wanted.override = 0;
        if (!rebuild && !memcmp(&wanted, &rendered[ch], sizeof(wanted))) continue;
        rendered[ch] = wanted;
        changed = 1;
        lane(bank, ch, &wanted);
    }
    cv_moved = 0;
    bank->zlanes = bank->zany = 0;
    for (u32 ch = 0; ch < 8; ++ch) {
        if (!bank->zm[ch]) continue;
        bank->zany = 1;
        for (u32 z = 0; z < ZONES; ++z)
            if (bank->zone[ch][z].mask) bank->zlanes |= (u8)(1u << ch);
    }
    if (!changed) return;
    if (!full)
        for (u32 ch = 0; ch < 8; ++ch)
            if (bank->zm[ch] && !(have >> ch & 1) && eq_mailbox.active->zm[ch] == bank->zm[ch])
                memcpy(bank->zone[ch], eq_mailbox.active->zone[ch], sizeof(bank->zone[ch]));
    force = 0;
    MEMORY_BARRIER();
    eq_mailbox.pending = bank;
}

/* The channel filter's settings are a preset's, as the EQ's. The foreground
 * publishes a complete bank of lane vectors and rebuilds only the lanes whose
 * effective settings changed; the renderer closes on each change by itself
 * (filter.S), so there is no glide step here. Resonance, Extra and Type
 * follow their CV here, as the EQ's routes do; the renderer moves the cutoff
 * by its CV each block, as stock moves pitch. A lane turned Off keeps the
 * vectors of its last setting, with the mask cleared, so the renderer can
 * fade it out through them. */
struct filter_mailbox_state filter_mailbox;
s32 filter_current[2][21][4] __attribute__((aligned(16)));
s32 filter_state[2][6][4] __attribute__((aligned(16)));
static struct filter_bank filter_banks[2];
static struct filter_value filter_base_used[8], filter_rendered[8], filter_last_on[8];
static u32 filter_force = 1;
#define CV_INPUT_BYTES 2u /* a calibrated input's halfword */
void filter_default(struct filter_value *value, u32 channel)
{
    (void)channel;
    memset(value, 0, sizeof(*value));
    value->cutoff = EQ_STEP_1K;
    value->extra = 50;
    for (u32 m = 0; m < FILTER_MOD_COUNT; ++m) {
        value->source[m] = EQ_CV_SOURCE_OFF;
        value->amount[m] = EQ_CV_AMOUNT_MAX;
    }
}
void filter_changed(void) { filter_force = 1; }
static u32 routed(const struct filter_value *value, u32 m)
{
    return value->source[m] != EQ_CV_SOURCE_OFF && value->amount[m];
}
u32 filter_modulated(const struct filter_value *value)
{
    for (u32 m = 0; m < FILTER_MOD_COUNT; ++m)
        if (routed(value, m)) return 1;
    return 0;
}
static s32 steps(float volts_amount, s32 per_volt)
{
    float x = volts_amount*per_volt;
    return (s32)(x + (x < 0 ? -0.5f : 0.5f));
}
static s32 clamped(s32 x, s32 low, s32 high) { return x < low ? low : x > high ? high : x; }
/* Type CV moves to the next type only once it is this far past the half-way
 * point, so noise near a boundary does not flip the type back and forth. */
#define FILTER_TYPE_HYSTERESIS 0.25f
static u8 type_held[8];
/* The type a Type route chooses for channel: the type nearest the CV, kept
 * until the CV is clearly nearer another. `keep` records it (the
 * foreground); the page's graph only reads. */
static u32 routed_type(const struct filter_value *value, u32 channel, float amount, u32 keep)
{
    float position = value->type + amount*FILTER_TYPE_STEPS_PER_VOLT;
    s32 held = type_held[channel];
    float distance = position - (float)held;
    if (held < FILTER_OFF + 1 || held > FILTER_TYPES - 1 || distance > 0.5f + FILTER_TYPE_HYSTERESIS ||
        distance < -0.5f - FILTER_TYPE_HYSTERESIS)
        held = (s32)(position + (position < 0 ? -0.5f : 0.5f));
    held = clamped(held, FILTER_OFF + 1, FILTER_TYPES - 1);
    if (keep) type_held[channel] = (u8)held;
    return (u32)held;
}
/* Every route but the cutoff's, which the renderer applies. */
static void filter_modulate(const struct filter_value *value, u32 channel, struct filter_value *out, u32 keep)
{
    *out = *value;
    for (u32 m = FILTER_MOD_RESONANCE; m < FILTER_MOD_COUNT; ++m) {
        if (!routed(value, m)) continue;
        float amount = value->amount[m]*(1.0f/EQ_CV_AMOUNT_MAX)*volts(value->source[m], channel);
        if (m == FILTER_MOD_TYPE) {
            /* Type moves through the filter types; an Off filter stays off. */
            if (value->type != FILTER_OFF) out->type = (u8)routed_type(value, channel, amount, keep);
        } else if (m == FILTER_MOD_RESONANCE)
            out->resonance = (u8)clamped(value->resonance + steps(amount, FILTER_STEPS_PER_VOLT), 0, FILTER_RESONANCE_MAX);
        else out->extra = (u8)clamped(value->extra + steps(amount, FILTER_STEPS_PER_VOLT), 0, FILTER_EXTRA_MAX);
    }
}
void filter_live(const struct filter_value *value, u32 channel, struct filter_value *out)
{
    filter_modulate(value, channel, out, 0);
    if (!routed(value, FILTER_MOD_CUTOFF)) return;
    float octaves = value->amount[FILTER_MOD_CUTOFF]*(1.0f/EQ_CV_AMOUNT_MAX)*FILTER_CUTOFF_OCTAVES_PER_VOLT*
        volts(value->source[FILTER_MOD_CUTOFF], channel);
    out->cutoff = (u16)clamped(value->cutoff + steps(octaves, EQ_STEPS_PER_OCTAVE), 0, EQ_STEP_MAX);
}
/* channel's inputs are the ones its cutoff CV reads (a Stereo/Right lane's
 * are its master's). */
static void filter_vectors(const struct filter_value *used, u32 channel, s32 row[FILTER_VECTORS])
{
    filter_lane(used, row);
    s32 input = routed(used, FILTER_MOD_CUTOFF) ? eq_cv_input(used->source[FILTER_MOD_CUTOFF], channel) : -1;
    if (input >= 0) {
        union { float f; s32 bits; } scale = { .f = used->amount[FILTER_MOD_CUTOFF]*(1.0f/EQ_CV_AMOUNT_MAX)*
            FILTER_CUTOFF_OCTAVES_PER_VOLT*EQ_CV_VOLTS_PER_COUNT };
        row[FILTER_VECTOR_CV_INPUT] = (input + (channel < 8 && (ta_hold_on >> channel & 1) ? (s32)TA_HOLD_ROW(channel) : 0))*(s32)CV_INPUT_BYTES;
        row[FILTER_VECTOR_CV_SCALE] = scale.bits;
        row[FILTER_VECTOR_DYNAMIC_MASK] = -1;
    }
}
static void filter_store(struct filter_bank *bank, u32 ch, u32 channel, const struct filter_value *v)
{
    s32 row[FILTER_VECTORS];
    if (v->type != FILTER_OFF) filter_last_on[ch] = *v;
    const struct filter_value *used = v->type != FILTER_OFF || !filter_last_on[ch].type ? v : &filter_last_on[ch];
    filter_vectors(used, channel, row);
    if (v->type == FILTER_OFF) row[FILTER_VECTOR_MASK] = 0;
    s32 (*group)[4] = bank->vector[ch/4];
    for (u32 n = 0; n < FILTER_VECTORS; ++n) group[n][ch%4] = row[n];
    /* The renderer skips the moving cutoff when no lane of the group uses it. */
    u32 moves = 0;
    for (u32 lane = 0; lane < 4; ++lane) moves |= group[FILTER_VECTOR_DYNAMIC_MASK][lane];
    group[FILTER_VECTOR_FLAGS][FILTER_FLAG_DYNAMIC] = moves != 0;
}
/* The zone sets, as eq_zones'. A set that is Off has its own vectors and a
 * clear mask; the renderer fades the lane out through its last On set's. */
static struct filter_value fzbase_used[8][ZONES], fzrendered[8][ZONES];
static void filter_zones(struct filter_bank *bank, const struct filter_bank *active, u32 ch, u32 master, u32 full,
                         u32 *changed, u32 *have)
{
    u32 on = ta_zone_filter(master);
    bank->zm[ch] = on ? (u8)(master + 1) : 0;
    if (bank->zm[ch] != (active ? active->zm[ch] : 0)) *changed = 1;
    if (!on) return;
    u32 rebuild = full || !active || active->zm[ch] != bank->zm[ch];
    for (u32 z = 0; z < ZONES; ++z) {
        struct filter_value wanted;
        if (master != ch) {
            wanted = fzrendered[master][z];
            wanted.cutoff = (u16)filter_right_cutoff(&wanted);
            wanted.right = 0;
            if (!rebuild && !memcmp(&wanted, &fzrendered[ch][z], sizeof(wanted))) continue;
        } else {
            const struct filter_value *base = ta_filter_zone(master, z);
            if (!rebuild && !memcmp(base, &fzbase_used[ch][z], sizeof(*base)) && !filter_modulated(base)) continue;
            fzbase_used[ch][z] = *base;
            filter_modulate(base, master, &wanted, z == ta_zone(master));
            wanted.override = 0;
            if (!rebuild && !memcmp(&wanted, &fzrendered[ch][z], sizeof(wanted))) continue;
        }
        fzrendered[ch][z] = wanted;
        if (!rebuild && !(*have >> ch & 1)) {
            memcpy(bank->zone[ch], active->zone[ch], sizeof(bank->zone[ch]));
            *have |= 1u << ch;
        }
        filter_vectors(&wanted, master, bank->zone[ch][z]);
        if (wanted.type == FILTER_OFF) bank->zone[ch][z][FILTER_VECTOR_MASK] = 0;
        *changed = 1;
    }
}
void filter_foreground_poll(void)
{
    if (filter_mailbox.pending) return;
    static u32 hold_seen;
    if (hold_seen != ta_hold_gen) { hold_seen = ta_hold_gen; filter_force = 1; }
    struct filter_bank *bank = filter_mailbox.active == &filter_banks[0] ? &filter_banks[1] : &filter_banks[0];
    u32 rebuild = filter_force || !filter_mailbox.active, changed = rebuild;
    const u32 full = rebuild;
    u32 have = 0;
    if (!rebuild) memcpy(bank, filter_mailbox.active, FILTER_BANK_FIXED);
    for (u32 ch = 0; ch < 8; ++ch) {
        u32 master = ch;
        master = ta_master(ch);
        filter_zones(bank, filter_mailbox.active, ch, master, full, &changed, &have);
        if (master != ch) {
            /* The master's settings, with the cutoff moved by the master's
             * right-side offset. Cutoff CV then moves both lanes. */
            struct filter_value right = filter_rendered[master];
            right.cutoff = (u16)filter_right_cutoff(&right);
            right.right = 0;
            memset(&filter_base_used[ch], ~0, sizeof(filter_base_used[ch]));
            if (rebuild || memcmp(&filter_rendered[ch], &right, sizeof(right))) {
                filter_rendered[ch] = right;
                changed = 1;
                filter_store(bank, ch, master, &filter_rendered[ch]);
            }
            continue;
        }
        const struct filter_value *base = ta_filter_base(master);
        if (!rebuild && !memcmp(base, &filter_base_used[ch], sizeof(*base)) && !filter_modulated(base)) continue;
        filter_base_used[ch] = *base;
        struct filter_value wanted;
        filter_modulate(base, master, &wanted, 1);
        wanted.override = 0;
        if (!rebuild && !memcmp(&wanted, &filter_rendered[ch], sizeof(wanted))) continue;
        filter_rendered[ch] = wanted;
        changed = 1;
        filter_store(bank, ch, master, &wanted);
    }
    bank->zlanes = bank->zany = 0;
    for (u32 ch = 0; ch < 8; ++ch) {
        if (!bank->zm[ch]) continue;
        bank->zany = 1;
        for (u32 z = 0; z < ZONES; ++z)
            if (bank->zone[ch][z][FILTER_VECTOR_MASK]) bank->zlanes |= (u8)(1u << ch);
    }
    if (!changed) return;
    if (!full)
        for (u32 ch = 0; ch < 8; ++ch)
            if (bank->zm[ch] && !(have >> ch & 1) && filter_mailbox.active->zm[ch] == bank->zm[ch])
                memcpy(bank->zone[ch], filter_mailbox.active->zone[ch], sizeof(bank->zone[ch]));
    filter_force = 0;
    MEMORY_BARRIER();
    filter_mailbox.pending = bank;
}
