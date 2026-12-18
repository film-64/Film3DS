#include "film.h"
#include "color_encoding.h"
#include "film_runtime_contract.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static float clamp01(float value)
{
    return fminf(fmaxf(value, 0), 1);
}

static char *skip_space(char *line)
{
    while (isspace((unsigned char)*line)) ++line;
    return line;
}

static bool values(char *line, float *out, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        char *end;
        const char *start = line + (*line == '+' || *line == '-');
        if ((!isdigit((unsigned char)*start) && *start != '.') ||
            (*start == '0' && (start[1] == 'x' || start[1] == 'X'))) return false;
        errno = 0;
        out[i] = strtof(line, &end);
        if (end == line || errno == ERANGE || !isfinite(out[i]) ||
            (*end && !isspace((unsigned char)*end))) return false;
        line = skip_space(end);
    }
    return *line == '\0';
}

static bool directive(char **line, const char *keyword)
{
    size_t length = strlen(keyword);
    if (strncmp(*line, keyword, length) ||
        ((*line)[length] && !isspace((unsigned char)(*line)[length]))) return false;
    *line = skip_space(*line + length);
    return true;
}

FilmStatus film_camera_color_load(FILE *file, FilmCameraColor *out)
{
    if (!file || !out) return FILM_INVALID;
    FilmCameraColor color;
    char row[160];
    for (unsigned i = 0; i < 3; ++i) {
        if (!fgets(row, sizeof row, file)) return ferror(file) ? FILM_IO : FILM_CORRUPT;
        if (!strchr(row, '\n') && !feof(file)) return FILM_CORRUPT;
        if (!values(skip_space(row), color.rows[i], 3)) return FILM_CORRUPT;
        for (unsigned c = 0; c < 3; ++c) if (fabsf(color.rows[i][c]) > 4) return FILM_CORRUPT;
    }
    int ch;
    do ch = fgetc(file); while (ch != EOF && isspace((unsigned char)ch));
    if (ch != EOF || ferror(file)) return ferror(file) ? FILM_IO : FILM_CORRUPT;
    *out = color;
    return FILM_OK;
}

/* CRC32 of exactly the bytes consumed by the parser, including comments,
 * CRLF and the last newline; no second file read or full-text allocation. */
static uint32_t lut_crc_byte(uint32_t crc, unsigned byte)
{
    static const uint32_t table[16] = {
        0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c
    };
    crc ^= byte;
    crc = (crc >> 4) ^ table[crc & 15];
    return (crc >> 4) ^ table[crc & 15];
}

static bool cube_comment_is(char *line, const char *comment)
{
    size_t length = strlen(comment);
    return !strncmp(line, comment, length) && !*skip_space(line + length);
}

FilmStatus film_lut_load(FILE *file, FilmLut *out, unsigned *error_line)
{
    if (error_line) *error_line = 0;
    if (!file || !out) return FILM_INVALID;
    FilmLut lut = { .max = {1, 1, 1} };
    uint32_t file_crc = UINT32_MAX;
    unsigned line_number = 0;
    size_t count = 0, expected = 0;
    bool have_title = false, have_min = false, have_max = false, have_range = false;
    bool have_input_transfer=false,have_output_transfer=false;
    bool fujifilm = false, fujifilm_log = false, fujifilm_gamut = false;
    const char log_header[] = "#Gamma:F-Log2C to ";
    FilmStatus status = FILM_CORRUPT;
    char buffer[1024];
    for (;;) {
        size_t length = 0;
        int ch;
        while ((ch = fgetc(file)) != EOF) {
            file_crc = lut_crc_byte(file_crc, (unsigned)ch);
            ++lut.source_bytes;
            if (ch == '\n') break;
            if (!ch || length == sizeof buffer - 1) { ++line_number; goto fail; }
            buffer[length++] = (char)ch;
        }
        if (ch == EOF && !length) break;
        buffer[length] = '\0';
        ++line_number;
        char *line = skip_space(buffer);
        if (!count && !strcmp(line, "# FILM3DS_TRILINEAR")) lut.trilinear = true;
        if (!count && !strcmp(line, "# FILM3DS_SHAPER_DARK_1_5")) lut.shadow_shaper = true;
        if (!count) {
            if (cube_comment_is(line, "#FUJIFILM Corporation")) fujifilm = true;
            if (!strncmp(line, "#Gamma:", sizeof "#Gamma:" - 1))
                fujifilm_log = !strncmp(line, log_header, sizeof log_header - 1) &&
                               *skip_space(line + sizeof log_header - 1);
            if (!strncmp(line, "#Gamut:", sizeof "#Gamut:" - 1))
                fujifilm_gamut = cube_comment_is(line, "#Gamut:F-GamutC to ITU-R BT.709");
        }
        /* Film3DS tags must form a pair and take precedence over vendor comments. */
        const char *input_key="# FILM3DS_INPUT ";
        const char *output_key="# FILM3DS_OUTPUT ";
        if (!strncmp(line,input_key,strlen(input_key))) {
            if(count||have_input_transfer||!film_color_encoding_parse(
                skip_space(line+strlen(input_key)),&lut.input))goto fail;
            have_input_transfer=true;
        } else if (!strncmp(line,output_key,strlen(output_key))) {
            if(count||have_output_transfer||!film_color_encoding_parse(
                skip_space(line+strlen(output_key)),&lut.output))goto fail;
            have_output_transfer=true;
        } else if (!strncmp(line,"# FILM3DS_INPUT",16)||
                   !strncmp(line,"# FILM3DS_OUTPUT",17))goto fail;
        bool quoted = false;
        for (char *c = line; *c; ++c) {
            if (*c == '"') quoted = !quoted;
            if (*c == '#' && !quoted) { *c = '\0'; break; }
        }
        if (quoted) goto fail;
        if (!*line) continue;

        if (isalpha((unsigned char)*line) || *line == '_') {
            if (count) goto fail;
            if (directive(&line, "TITLE")) {
                if (have_title || *line++ != '"') goto fail;
                char *end = strchr(line, '"');
                if (!end || *skip_space(end + 1)) goto fail;
                have_title = true;
            } else if (directive(&line, "LUT_3D_SIZE")) {
                char *end;
                if (!isdigit((unsigned char)*line)) goto fail;
                errno = 0;
                unsigned long n = strtoul(line, &end, 10);
                if (lut.size || errno == ERANGE || *skip_space(end)) goto fail;
                if (n < 2 || n > 256) {
                    status = FILM_UNSUPPORTED;
                    goto fail;
                }
                lut.size = (unsigned)n;
                expected = n * n * n;
                lut.samples = malloc(expected * sizeof *lut.samples);
                if (!lut.samples) { status = FILM_NOMEM; goto fail; }
            } else if (directive(&line, "DOMAIN_MIN")) {
                float v[3];
                if (have_min || have_range || !values(line, v, 3)) goto fail;
                lut.min = (FilmRgb){v[0], v[1], v[2]};
                have_min = true;
            } else if (directive(&line, "DOMAIN_MAX")) {
                float v[3];
                if (have_max || have_range || !values(line, v, 3)) goto fail;
                lut.max = (FilmRgb){v[0], v[1], v[2]};
                have_max = true;
            } else if (directive(&line, "LUT_3D_INPUT_RANGE")) {
                float v[2];
                if (have_range || have_min || have_max || !values(line, v, 2)) goto fail;
                lut.min = (FilmRgb){v[0], v[0], v[0]};
                lut.max = (FilmRgb){v[1], v[1], v[1]};
                have_range = true;
            } else {
                status = FILM_UNSUPPORTED;
                goto fail;
            }
        } else {
            float v[3];
            if (count == expected || !values(line, v, 3)) goto fail;
            lut.samples[count++] = (FilmRgb){v[0], v[1], v[2]};
        }
    }
    if (ferror(file)) { status = FILM_IO; goto fail; }
    if (have_input_transfer!=have_output_transfer)goto fail;
    lut.vendor_transfer = !have_input_transfer && fujifilm && fujifilm_log && fujifilm_gamut;
    if (lut.vendor_transfer) {
        lut.input = FILM_FLOG2C;
        lut.output = FILM_REC709;
    }
    lut.has_transfer = have_input_transfer || lut.vendor_transfer;
    if (!expected || count != expected || lut.min.r >= lut.max.r ||
        lut.min.g >= lut.max.g || lut.min.b >= lut.max.b ||
        !isfinite(lut.max.r - lut.min.r) || !isfinite(lut.max.g - lut.min.g) ||
        !isfinite(lut.max.b - lut.min.b)) goto fail;
    lut.source_crc32 = ~file_crc;
    *out = lut;
    return FILM_OK;
fail:
    free(lut.samples);
    if (error_line) *error_line = line_number;
    return status;
}

bool film_lut_geometry_valid(const FilmLut *lut)
{
    if(!lut||!lut->samples||lut->size<2||lut->size>256||
       (lut->has_transfer&&(!film_color_encoding(lut->input)||!film_color_encoding(lut->output))))
        return false;
    const float spans[]={lut->max.r-lut->min.r,lut->max.g-lut->min.g,lut->max.b-lut->min.b};
    for(unsigned i=0;i<3;++i)if(!isfinite(spans[i])||!(spans[i]>0))return false;
    return true;
}

void film_lut_free(FilmLut *lut)
{
    free(lut->samples);
    free(lut->blend_samples);
    *lut = (FilmLut){0};
}

static FilmRgb sample_lattice(const FilmLut *lut, const FilmRgb *samples, FilmRgb color)
{
    const float in[] = {color.r, color.g, color.b};
    const float low[] = {lut->min.r, lut->min.g, lut->min.b};
    const float high[] = {lut->max.r, lut->max.g, lut->max.b};
    unsigned n = lut->size, base = 0, stride[] = {1, n, n * n};
    unsigned order[] = {0, 1, 2};
    float fraction[3];
    for (unsigned i = 0; i < 3; ++i) {
        float position = clamp01((in[i] - low[i]) / (high[i] - low[i]));
        if (lut->shadow_shaper) position = powf(position, 2.0f / 3.0f);
        float cell = position * (n - 1);
        unsigned index = (unsigned)cell;
        if (index == n - 1) --index;
        base += index * stride[i];
        fraction[i] = cell - index;
    }
    FilmRgb result = {0, 0, 0};
    if (lut->trilinear) {
        for (unsigned corner = 0; corner < 8; ++corner) {
            float weight = 1;
            unsigned index = base;
            for (unsigned i = 0; i < 3; ++i) {
                bool upper = (corner >> i) & 1;
                if (upper) index += stride[i];
                weight *= upper ? fraction[i] : 1 - fraction[i];
            }
            FilmRgb vertex = samples[index];
            result.r += weight * vertex.r;
            result.g += weight * vertex.g;
            result.b += weight * vertex.b;
        }
        return result;
    }
    for (unsigned i = 1; i < 3; ++i) {
        for (unsigned j = i; j && fraction[order[j]] > fraction[order[j - 1]]; --j) {
            unsigned swap = order[j];
            order[j] = order[j - 1];
            order[j - 1] = swap;
        }
    }
    // Walk the tetrahedron from its lowest to highest corner in fraction order.
    float previous = 1;
    for (unsigned i = 0; i < 4; ++i) {
        float next = i < 3 ? fraction[order[i]] : 0;
        float weight = previous - next;
        FilmRgb vertex = samples[base];
        result.r += weight * vertex.r;
        result.g += weight * vertex.g;
        result.b += weight * vertex.b;
        if (i < 3) base += stride[order[i]];
        previous = next;
    }
    return result;
}

FilmRgb film_lut_sample(const FilmLut *lut, FilmRgb color)
{
    return sample_lattice(lut,lut->samples,color);
}

float film_srgb_linear_luma(FilmRgb code)
{
    return .2126f * film_srgb_decode_component(code.r) + .7152f * film_srgb_decode_component(code.g) + .0722f * film_srgb_decode_component(code.b);
}

FilmRgb film_srgb_add_halation(FilmRgb code, float energy)
{
    if (energy <= 0) return code;
    return (FilmRgb){film_srgb_encode_component(film_srgb_decode_component(code.r) + energy),
                     film_srgb_encode_component(film_srgb_decode_component(code.g) + energy * .27f),
                     film_srgb_encode_component(film_srgb_decode_component(code.b) + energy * .06f)};
}

static FilmRgb lut_input(FilmRgb color, FilmTransfer transfer)
{
    /* Preserve the exact legacy sRGB bypass; profiles are validated upstream. */
    if (transfer == FILM_SRGB) return color;
    return film_color_encode_linear(film_color_decode_linear(color, FILM_SRGB), transfer);
}

static FilmRgb lut_output(FilmRgb color, FilmTransfer transfer)
{
    if (transfer == FILM_SRGB) return color;
    return film_color_encode_linear(film_color_decode_linear(color, transfer), FILM_SRGB);
}

static bool valid_hsl(FilmHsl a)
{
    return isfinite(a.hue) && fabsf(a.hue) <= 180 &&
           isfinite(a.saturation) && fabsf(a.saturation) <= 1 &&
           isfinite(a.lightness) && fabsf(a.lightness) <= 1;
}

FilmStatus film_profile_validate(const FilmProfile *p)
{
    if (!p || (unsigned)p->input > FILM_FLOG2C || (unsigned)p->output > FILM_FLOG2C ||
        !isfinite(p->strength) || p->strength < 0 || p->strength > 1 ||
        !isfinite(p->exposure) || fabsf(p->exposure) > 8 || !valid_hsl(p->global)) return FILM_INVALID;
    for (unsigned i = 0; i < 12; ++i) if (!valid_hsl(p->zones[i])) return FILM_INVALID;
    if (p->input == FILM_VENDOR_LOG || p->output == FILM_VENDOR_LOG) return FILM_UNSUPPORTED;
    return FILM_OK;
}

static FilmRgb adjust_hsl(FilmRgb c, const FilmProfile *p)
{
    float max = fmaxf(c.r, fmaxf(c.g, c.b));
    float min = fminf(c.r, fminf(c.g, c.b));
    float delta = max - min, lightness = (max + min) * 0.5f;
    float hue = 0, saturation = 0;
    FilmHsl adjustment = p->global;
    if (delta > 1e-6f) {
        saturation = delta / (1 - fabsf(2 * lightness - 1));
        if (max == c.r) hue = (c.g - c.b) / delta;
        else if (max == c.g) hue = 2 + (c.b - c.r) / delta;
        else hue = 4 + (c.r - c.g) / delta;
        if (hue < 0) hue += 6;
        float zone = hue * 2;
        unsigned a = (unsigned)zone % 12, b = (a + 1) % 12;
        float t = zone - floorf(zone);
        adjustment.hue += (1 - t) * p->zones[a].hue + t * p->zones[b].hue;
        adjustment.saturation += (1 - t) * p->zones[a].saturation + t * p->zones[b].saturation;
        adjustment.lightness += (1 - t) * p->zones[a].lightness + t * p->zones[b].lightness;
    }
    if (!adjustment.hue && !adjustment.saturation && !adjustment.lightness) return c;
    lightness = clamp01(lightness + adjustment.lightness);
    if (delta <= 1e-6f) return (FilmRgb){lightness, lightness, lightness};
    saturation = clamp01(saturation * (1 + adjustment.saturation));
    hue = fmodf(hue + adjustment.hue / 60 + 6, 6);
    float chroma = (1 - fabsf(2 * lightness - 1)) * saturation;
    float secondary = chroma * (1 - fabsf(fmodf(hue, 2) - 1));
    float match = lightness - chroma * 0.5f;
    const FilmRgb sectors[] = {{chroma, secondary, 0}, {secondary, chroma, 0},
        {0, chroma, secondary}, {0, secondary, chroma}, {secondary, 0, chroma}, {chroma, 0, secondary}};
    FilmRgb rgb = sectors[(unsigned)hue];
    return (FilmRgb){rgb.r + match, rgb.g + match, rgb.b + match};
}

FilmGrade film_grade_prepare(const FilmLut *lut, const FilmProfile *p)
{
    FilmGrade grade = {p->strength ? lut : NULL, p, p->exposure ? exp2f(p->exposure) : 1,
                       p->global.hue || p->global.saturation || p->global.lightness};
    for (unsigned i = 0; i < 12 && !grade.has_hsl; ++i) {
        FilmHsl zone = p->zones[i];
        grade.has_hsl = zone.hue || zone.saturation || zone.lightness;
    }
    return grade;
}

FilmRgb film_camera_color_apply(FilmRgb code, const FilmCameraColor *color)
{
    if (!color) return code;
    const float rgb[] = {film_srgb_decode_component(code.r), film_srgb_decode_component(code.g), film_srgb_decode_component(code.b)};
    float mapped[3];
    for (unsigned i = 0; i < 3; ++i)
        mapped[i] = film_srgb_encode_component(color->rows[i][0] * rgb[0] +
                                color->rows[i][1] * rgb[1] + color->rows[i][2] * rgb[2]);
    return (FilmRgb){mapped[0], mapped[1], mapped[2]};
}

static FilmRgb sample_lut_extended(const FilmLut *lut, FilmRgb color)
{
    float input[] = {color.r, color.g, color.b};
    float low[] = {lut->min.r, lut->min.g, lut->min.b};
    float high[] = {lut->max.r, lut->max.g, lut->max.b};
    float boundary[3];
    for (unsigned i = 0; i < 3; ++i)
        boundary[i] = fminf(high[i], fmaxf(low[i], input[i]));
    FilmRgb base = film_lut_sample(lut, (FilmRgb){boundary[0], boundary[1], boundary[2]});
    FilmRgb result = base;
    // Use the adjacent cell to extend the edge in the same encoding.
    for (unsigned i = 0; i < 3; ++i) {
        if (input[i] == boundary[i]) continue;
        float inside[3] = {boundary[0], boundary[1], boundary[2]};
        float cell = (high[i] - low[i]) / (lut->size - 1);
        inside[i] += input[i] < low[i] ? cell : -cell;
        float step = inside[i] - boundary[i];
        if (!step) continue;
        FilmRgb next = film_lut_sample(lut, (FilmRgb){inside[0], inside[1], inside[2]});
        float ratio = (input[i] - boundary[i]) / step;
        result.r += ratio * (next.r - base.r);
        result.g += ratio * (next.g - base.g);
        result.b += ratio * (next.b - base.b);
    }
    return result;
}

/* Opt-in output mapping in linear working RGB, after LUT decoding and the
 * legacy strength blend, before creative post curves and final quantization.
 * One positive scale preserves RGB ratios; negative channels are left for the
 * existing final gamut handling. This is not a gamut-compression operator. */
static FilmRgb output_peak_shoulder(FilmRgb color)
{
    FilmRgb linear={film_srgb_decode_component(color.r),film_srgb_decode_component(color.g),film_srgb_decode_component(color.b)};
    float peak=fmaxf(linear.r,fmaxf(linear.g,linear.b));
    const float knee=.75f;
    if (peak<=knee) return color;
    float gain=(knee+(1-knee)*(-expm1f(-(peak-knee)/(1-knee))))/peak;
    return (FilmRgb){film_srgb_encode_component(linear.r*gain),film_srgb_encode_component(linear.g*gain),film_srgb_encode_component(linear.b*gain)};
}

static FilmRgb apply_lut(FilmRgb color, const FilmGrade *grade, bool extended, const FilmRgb *linear)
{
    const FilmProfile *p = grade->profile;
    if (p->exposure) {
        float gain = grade->exposure_gain;
        color = (FilmRgb){film_srgb_encode_component(film_srgb_decode_component(color.r) * gain),
                         film_srgb_encode_component(film_srgb_decode_component(color.g) * gain),
                         film_srgb_encode_component(film_srgb_decode_component(color.b) * gain)};
    }
    if (grade->lut) {
        const FilmLut *lut = grade->lut;
        FilmTransfer input_encoding = lut->has_transfer ? lut->input : p->input;
        FilmTransfer output_encoding = lut->has_transfer ? lut->output : p->output;
        FilmRgb input = linear ? film_color_encode_linear(*linear,input_encoding) : lut_input(color, input_encoding);
        bool outside = input.r < lut->min.r || input.r > lut->max.r ||
                       input.g < lut->min.g || input.g > lut->max.g ||
                       input.b < lut->min.b || input.b > lut->max.b;
        bool use_blend = lut->blend_samples && p->strength == lut->blend_strength &&
            input_encoding == FILM_SRGB && output_encoding == FILM_SRGB &&
            !lut->shadow_shaper && !outside &&
            input.r == color.r && input.g == color.g && input.b == color.b;
#ifdef FILM_HOST_LUT_LIMITS
        /* The diagnostic records the original mapped LUT values, not the mix. */
        use_blend = false;
#endif
        if (use_blend)
            color = sample_lattice(lut,lut->blend_samples,input);
        else {
            FilmRgb mapped = extended && outside && input_encoding == output_encoding && !lut->shadow_shaper
                ? sample_lut_extended(lut, input) : film_lut_sample(lut, input);
            mapped = lut_output(mapped, output_encoding);
#ifdef FILM_HOST_LUT_LIMITS
            extern void film_observe_lut(FilmRgb, const FilmLut *, bool, FilmRgb);
            film_observe_lut(input,lut,extended && outside && input_encoding==output_encoding &&
                             !lut->shadow_shaper,mapped);
#endif
            color = (FilmRgb){color.r * (1 - p->strength) + mapped.r * p->strength,
                              color.g * (1 - p->strength) + mapped.g * p->strength,
                              color.b * (1 - p->strength) + mapped.b * p->strength};
        }
        if (p->strength>0 && lut->has_adapter && lut->has_output_intent &&
            lut->scene_output && lut->map_output_peak)
            color=output_peak_shoulder(color);
    }
    return color;
}

FilmRgb film_grade_pixel(FilmRgb color, const FilmGrade *grade)
{
    color = apply_lut(color, grade, false, NULL);
    color = (FilmRgb){clamp01(color.r), clamp01(color.g), clamp01(color.b)};
    return grade->has_hsl ? adjust_hsl(color, grade->profile) : color;
}

float film_tone_limit(FilmToneControl control, float value)
{
    float max = control == FILM_TONE_EV ? 4 : 1;
    float min = control == FILM_TONE_SHOULDER ? 0 : -max;
    return fmaxf(min, fminf(value, max));
}

static bool prepare_output_curve(float curve[4][4],const FilmTone *tone)
{
    const float *v = tone->value;
    float shadows = v[FILM_TONE_SHADOWS], mid = v[FILM_TONE_MID], high = v[FILM_TONE_HIGH];
    if(!shadows&&!mid&&!high)return false;
    /* Blend knot offsets with smoothstep, leaving the base ramp unchanged.
     * Nonnegative blend weights keep every control direction consistent.
     * Minimum knot gap is .12 > .25/3: the curve derivative stays positive
     * even at all +/-5 combinations. Joins have slope 1 on both sides. */
    float spread = FILM_CURVE_MID_RANGE * FILM_CURVE_MID_SPREAD * mid;
    float offset[] = {-shadows * (shadows < 0 ? FILM_CURVE_BLACK_LIFT : FILM_CURVE_BLACK_PUSH),
        -FILM_CURVE_SHADOW_RANGE * shadows + spread,
        FILM_CURVE_MID_RANGE * mid,
        FILM_CURVE_HIGH_RANGE * high + spread,
        high * (high < 0 ? FILM_CURVE_WHITE_PULL : FILM_CURVE_WHITE_PUSH)};
    for (unsigned i = 0; i < 4; ++i) {
        float delta = offset[i + 1] - offset[i];
        curve[i][0] = i * .25f + offset[i];
        curve[i][1] = .25f;
        curve[i][2] = 3 * delta;
        curve[i][3] = -2 * delta;
    }
    return true;
}

static void output_controls(float values[3],const FilmTone *tone)
{
    values[0]=tone->value[FILM_TONE_SHADOWS];
    values[1]=tone->value[FILM_TONE_MID];
    values[2]=tone->value[FILM_TONE_HIGH];
}

FilmStatus film_bake_output_grade(const FilmRecipe *recipe,FilmOutputBake *out)
{
    if(!out)return FILM_INVALID;
    out->ready=false;
    if(film_recipe_validate(recipe)!=FILM_OK)return FILM_INVALID;
    FilmOutputBake result={.post_ev=recipe->tone.value[FILM_TONE_EV],.ready=true};
    result.post_gain=exp2f(result.post_ev);
    output_controls(result.curve_controls,&recipe->output_tone);
    result.curve_active=prepare_output_curve(result.curve,&recipe->output_tone);
    *out=result;
    return FILM_OK;
}

FilmDevelopGrade film_develop_grade_prepare_baked(const FilmLut *lut,const FilmRecipe *recipe,
                                                  const FilmOutputBake *bake)
{
    float post_ev=recipe->tone.value[FILM_TONE_EV];
    FilmDevelopGrade grade = {.grade = film_grade_prepare(lut, &recipe->profile),
        .tone = recipe->tone,
        .post_gain=bake&&bake->ready&&bake->post_ev==post_ev?bake->post_gain:exp2f(post_ev),
        .input_tone = recipe->input_tone,
        .input_gain = exp2f(recipe->input_tone.value[FILM_TONE_EV])};
    grade.tone.value[FILM_TONE_SATURATION] +=
        recipe->base_saturation * (1 + grade.tone.value[FILM_TONE_SATURATION]);
    for (unsigned i = 0; i < FILM_TONE_COUNT; ++i) grade.active |= grade.tone.value[i] != 0;
    for (unsigned i = 0; i < FILM_TONE_COUNT; ++i) grade.input_active |= grade.input_tone.value[i] != 0;
    float actual[3];
    output_controls(actual,&recipe->output_tone);
    if(bake&&bake->ready&&!memcmp(actual,bake->curve_controls,sizeof actual)){
        grade.output_active=bake->curve_active;
        if(grade.output_active)memcpy(grade.output_curve,bake->curve,sizeof grade.output_curve);
    }else grade.output_active=prepare_output_curve(grade.output_curve,&recipe->output_tone);
    grade.white_balance_active=recipe->white_balance.kelvin || recipe->white_balance.red || recipe->white_balance.blue;
    film_white_balance_matrix(recipe->white_balance,grade.white_balance);
    return grade;
}

FilmDevelopGrade film_develop_grade_prepare(const FilmLut *lut,const FilmRecipe *recipe)
{
    return film_develop_grade_prepare_baked(lut,recipe,NULL);
}

static float linear_luma(FilmRgb rgb)
{
    return .2126f * rgb.r + .7152f * rgb.g + .0722f * rgb.b;
}

static FilmRgb decode_rgb(FilmRgb code)
{
    return (FilmRgb){film_srgb_decode_component(code.r), film_srgb_decode_component(code.g), film_srgb_decode_component(code.b)};
}

static FilmRgb encode_rgb(FilmRgb rgb)
{
    return (FilmRgb){film_srgb_encode_component(rgb.r), film_srgb_encode_component(rgb.g), film_srgb_encode_component(rgb.b)};
}

static bool in_gamut(FilmRgb rgb)
{
    return rgb.r >= 0 && rgb.r <= 1 && rgb.g >= 0 && rgb.g <= 1 && rgb.b >= 0 && rgb.b <= 1;
}

static float tone_luma(float y, const FilmTone *tone)
{
    const float *v = tone->value;
    if (y >= 0 && y < .18f) {
        float x = y / .18f;
        y += .18f * v[FILM_TONE_SHADOWS] * x * (1 - x) * (1 - x);
    }
    // The three offsets taper to adjacent anchors. The bounded offsets keep their order.
    float black = .035f * v[FILM_TONE_BLACK];
    float mid = .075f * v[FILM_TONE_MID];
    float high = .12f * v[FILM_TONE_HIGH];
    if (y <= 0) y += black;
    else if (y < .18f) y += black + (mid - black) * (y / .18f);
    else if (y < .65f) y += mid + (high - mid) * ((y - .18f) / .47f);
    else if (y < 1) y += high * ((1 - y) / .35f);

    float width = .55f * v[FILM_TONE_SHOULDER];
    float knee = 1 - width;
    if (width > 0 && y > knee) {
        float above = y - knee;
        y = knee + width * (above / (width + above));
    }
    return y;
}

static FilmRgb extended_hsl(FilmRgb color, const FilmProfile *profile)
{
    float low = fminf(0, fminf(color.r, fminf(color.g, color.b)));
    float high = fmaxf(1, fmaxf(color.r, fmaxf(color.g, color.b)));
    float range = high - low;
    FilmRgb normalized = {(color.r - low) / range, (color.g - low) / range, (color.b - low) / range};
    FilmRgb adjusted = adjust_hsl(normalized, profile);
    return (FilmRgb){low + adjusted.r * range, low + adjusted.g * range, low + adjusted.b * range};
}

FilmRgb film_fit_chroma(FilmRgb rgb, float y, float chroma)
{
    float target = clamp01(y);
    float high = fmaxf(rgb.r, fmaxf(rgb.g, rgb.b)) - y;
    float low = y - fminf(rgb.r, fminf(rgb.g, rgb.b));
    if (high > 0) chroma = fminf(chroma, (1 - target) / high);
    if (low > 0) chroma = fminf(chroma, target / low);
    return (FilmRgb){target + chroma * (rgb.r - y), target + chroma * (rgb.g - y),
                     target + chroma * (rgb.b - y)};
}

/* Positive Color preserves sRGB HSL lightness/hue. The old linear-Y gamut
 * limiter often reduced +100% to nearly zero for bright colors. Negative
 * values deliberately retain the established linear-light desaturation. */
static FilmRgb color_saturation(FilmRgb linear,float saturation)
{
    /* Fit only chroma, keeping gray anchors and linear luminance intact.
     * Roll off the last quarter of the available positive excursion. */
    float y=linear_luma(linear);
    float peak=fmaxf(linear.r,fmaxf(linear.g,linear.b));
    float headroom=1-y,excess=peak-y-.75f*headroom;
    if(headroom>0 && excess>0 && peak>y){
        float span=.25f*headroom;
        float gain=(.75f*headroom+span*excess/(span+excess))/(peak-y);
        linear=(FilmRgb){y+(linear.r-y)*gain,y+(linear.g-y)*gain,y+(linear.b-y)*gain};
    }
    if(saturation<=0)
        return encode_rgb(film_fit_chroma(linear,linear_luma(linear),1+saturation));
    FilmRgb code=encode_rgb(linear);
    if(!in_gamut(code))
        return encode_rgb(film_fit_chroma(linear,linear_luma(linear),1+saturation));
    float hi=fmaxf(code.r,fmaxf(code.g,code.b));
    float lo=fminf(code.r,fminf(code.g,code.b));
    float delta=hi-lo,light=(hi+lo)*.5f;
    float available=1-fabsf(2*light-1);
    if(delta<1e-7f||available<1e-7f)return code;
    float original=delta/available;
    /* Compress only the requested increase as it approaches the remaining
     * HSL gamut. Never reduce existing chroma or force every bright hue to 1. */
    float room=1-original;
    if(room<=0)return code;
    float increase=original*saturation;
    float target=original+increase*room/(room+increase);
    float ratio=target/original;
    return (FilmRgb){
        clamp01(light+(code.r-light)*ratio),
        clamp01(light+(code.g-light)*ratio),
        clamp01(light+(code.b-light)*ratio)};
}
static FilmRgb apply_input_tone(FilmRgb color, const FilmDevelopGrade *grade)
{
    FilmRgb rgb = decode_rgb(color);
    float gain = grade->input_gain;
    rgb = (FilmRgb){rgb.r * gain, rgb.g * gain, rgb.b * gain};
    float y = linear_luma(rgb), mapped = y;
    const float *v = grade->input_tone.value;
    /* Ordered linear-light anchors: all 11^3 H/M/S combinations are monotonic.
     * Positive shadows deepen blacks; positive highlights brighten highlights.
     * 0 is identity, and exposure headroom beyond white is left intact for LUTs. */
    const float x[] = {0, .04f, .18f, .65f, 1};
    const float target[] = {0, .04f - .02f * v[FILM_TONE_SHADOWS],
        .18f + .035f * v[FILM_TONE_MID], .65f + .12f * v[FILM_TONE_HIGH], 1};
    if (y > 0 && y < 1) {
        unsigned i = 0;
        while (i < 3 && y > x[i + 1]) ++i;
        mapped = target[i] + (target[i + 1] - target[i]) * (y - x[i]) / (x[i + 1] - x[i]);
    }
    if (y > 1e-6f) {
        float scale = mapped / y;
        rgb = (FilmRgb){rgb.r * scale, rgb.g * scale, rgb.b * scale};
    }
    return encode_rgb(rgb);
}

/* Taper the Color boost only for near-neutral, very dark input. Measure
 * before post EV/curves so lifting the shadows cannot turn sensor tint
 * into a strongly colored patch. Real dark colors retain the full boost. */
static float shadow_color_amount(FilmRgb rgb, float amount)
{
    float y = linear_luma(rgb);
    if (amount <= 0 || y >= .025f) return amount;
    float spread = fmaxf(rgb.r, fmaxf(rgb.g, rgb.b)) - fminf(rgb.r, fminf(rgb.g, rgb.b));
    float chromatic = clamp01((spread / fmaxf(y, .001f) - .05f) / .15f);
    float lit = clamp01((y - .004f) / .021f);
    float protect = (1 - lit * lit * (3 - 2 * lit)) * (1 - chromatic);
    return amount * (1 - protect);
}

static FilmRgb apply_output_curve(FilmRgb rgb, const FilmDevelopGrade *grade, float protection)
{
    float y = linear_luma(rgb);
    float code = film_srgb_encode_component(y);
    float position = clamp01(code) * 4;
    unsigned segment = (unsigned)position;
    if (segment > 3) segment = 3;
    float t = position - segment;
    const float *c = grade->output_curve[segment];
    float curve = ((c[3] * t + c[2]) * t + c[1]) * t + c[0];
    float mapped = clamp01(curve);
    if (protection > 0) {
        /* Extend the terminal knot at its existing unit slope rather than
         * collapsing all exposed highlights to a constant. Soften the
         * final 10% of display code with a C1 rational shoulder. */
        float extended = curve + fmaxf(0, code - 1);
        float above = extended - .9f;
        if (above > 0) extended = .9f + .1f * above / (.1f + above);
        mapped += protection * (clamp01(extended) - mapped);
    }
    mapped = film_srgb_decode_component(mapped);
    if (y > 1e-6f) {
        float scale = mapped / y;
        return (FilmRgb){rgb.r * scale, rgb.g * scale, rgb.b * scale};
    }
    float shift = mapped - y;
    return (FilmRgb){rgb.r + shift, rgb.g + shift, rgb.b + shift};
}

static FilmRgb develop_pixel(FilmRgb color, const FilmDevelopGrade *grade,const FilmRgb *linear)
{
    if (grade->white_balance_active) color=film_white_balance_apply(color,grade->white_balance);
    if (grade->input_active) color = apply_input_tone(color, grade);
    color = apply_lut(color, &grade->grade, true, linear);
    bool bounded = in_gamut(color);
    if (!bounded) {
        // Keep arbitrary LUT samples within the numeric range of the linear math.
        const float limit = 4096;
        color = (FilmRgb){fmaxf(-limit, fminf(color.r, limit)),
                          fmaxf(-limit, fminf(color.g, limit)),
                          fmaxf(-limit, fminf(color.b, limit))};
    }
    if (grade->active || grade->output_active) {
        FilmRgb rgb = decode_rgb(color);
        float amount = grade->tone.value[FILM_TONE_SATURATION];
        float saturation = shadow_color_amount(rgb, amount);
        float gain = grade->post_gain;
        rgb = (FilmRgb){rgb.r * gain, rgb.g * gain, rgb.b * gain};
        float y = linear_luma(rgb);
        float mapped = tone_luma(y, &grade->tone);
        if (mapped != y) {
            if (y > 1e-6f && mapped >= 0) {
                float scale = mapped / y;
                rgb = (FilmRgb){rgb.r * scale, rgb.g * scale, rgb.b * scale};
            } else {
                float shift = mapped - y;
                rgb = (FilmRgb){rgb.r + shift, rgb.g + shift, rgb.b + shift};
            }
        }
        if (grade->output_active) rgb = apply_output_curve(rgb, grade, clamp01(4 * fabsf(amount)));
        if (!grade->grade.has_hsl) return color_saturation(rgb,saturation);
        color = extended_hsl(encode_rgb(rgb), grade->grade.profile);
        rgb = decode_rgb(color);
        return color_saturation(rgb,saturation);
    }
    if (grade->grade.has_hsl) {
        color = extended_hsl(color, grade->grade.profile);
        bounded = in_gamut(color);
    }
    if (bounded) return color;
    FilmRgb rgb = decode_rgb(color);
    return encode_rgb(film_fit_chroma(rgb, linear_luma(rgb), 1));
}

FilmRgb film_develop_grade_pixel(FilmRgb color,const FilmDevelopGrade *grade)
{
    return develop_pixel(color,grade,NULL);
}

FilmRgb film_scene_grade_pixel(FilmRgb linear,const FilmDevelopGrade *grade)
{
    /* Encoded input edits and profile exposure modify the lookup input.
     * Only use the original signed linear value while it is still equivalent. */
    bool direct=!grade->white_balance_active && !grade->input_active && !grade->grade.profile->exposure;
    return develop_pixel(encode_rgb(linear),grade,direct?&linear:NULL);
}

FilmRgb film_grade(FilmRgb color, const FilmLut *lut, const FilmProfile *p)
{
    FilmGrade grade = film_grade_prepare(lut, p);
    return film_grade_pixel(color, &grade);
}
