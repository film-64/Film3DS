#include "platform_qa.h"
#include "platform_develop.h"
#include "preview_texture.h"
#include "debug.h"

#include <3ds.h>
#include <citro2d.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

uint64_t film_3ds_debug_microseconds(void *context)
{
    (void)context;
    return (uint64_t)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000.0));
}

void film_3ds_y2r_check(FILE *log)
{
    FilmFrame frame = {0};
    FilmImage cpu = {0};
    FilmStatus status = film_mock_capture(&frame);
    if (status == FILM_OK) status = film_rgb24(&frame.source, FILM_601_FULL, &cpu);
    if (status == FILM_OK) {
        static const unsigned lines[] = {2, 4, 8};
        char outcomes[3][16];
        for (unsigned test = 0; test < 3; ++test) {
            FilmImage gpu = {0};
            uint32_t rc = 0;
            status = film_y2r_convert(&frame.source, FILM_601_FULL, lines[test], &gpu, &rc);
            if (status == FILM_OK) {
                unsigned max = 0;
                uint64_t sum = 0;
                for (size_t i = 0; i < (size_t)640 * 480 * 3; ++i) {
                    unsigned difference = abs((int)gpu.pixels[i] - cpu.pixels[i]);
                    if (difference > max) max = difference;
                    sum += difference;
                }
                if (log) fprintf(log, "Y2R %u lines max=%u mean=%.3f\n",
                                     lines[test], max, sum / (640.0 * 480 * 3));
                snprintf(outcomes[test], sizeof outcomes[test], "max %u", max);
                if (max > 4) status = FILM_DEVICE;
            } else {
                snprintf(outcomes[test], sizeof outcomes[test], "%s",
                         status == FILM_DEVICE && !rc ? "timeout" : film_status_name(status));
            }
            char operation[32];
            snprintf(operation, sizeof operation, "Y2R %u lines %s", lines[test], outcomes[test]);
            film_log(log, operation, status, rc);
            film_image_free(&gpu);
        }
    } else {
        film_log(log, "Y2R setup", status, 0);
    }
    film_frame_free(&frame);
    film_image_free(&cpu);
}

static FilmStatus measure_frames(FilmCamera *camera, bool keep_stream, FilmCaptureTiming *times, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        FilmFrame frame = {0};
        FilmStatus status = film_camera_measure(camera, &frame, keep_stream, &times[i]);
        if (status == FILM_OK && (frame.camera != camera->sensor || frame.source.width != 640 ||
                                  frame.source.height != 480 || frame.source.format != FILM_YUYV))
            status = FILM_CORRUPT;
        film_frame_free(&frame);
        if (status != FILM_OK) return status;
    }
    return FILM_OK;
}

static unsigned median_index(const FilmCaptureTiming times[3])
{
    unsigned order[] = {0, 1, 2};
    for (unsigned i = 1; i < 3; ++i) {
        for (unsigned j = i; j > 0 && times[order[j]].total_us < times[order[j - 1]].total_us; --j) {
            unsigned index = order[j];
            order[j] = order[j - 1];
            order[j - 1] = index;
        }
    }
    return order[1];
}

void film_3ds_camera_probe(char rows[6][72], FILE *log, const char *const sensors[4],
                           void (*show)(const FilmImage *, FilmYuv))
{
    memset(rows, 0, 6 * sizeof rows[0]);
    for (FilmSensor sensor = FILM_CAMERA_REAR1; sensor <= FILM_CAMERA_FRONT; ++sensor) {
        unsigned row = 2 * (sensor - FILM_CAMERA_REAR1);
        FilmCamera camera = {0};
        FilmCaptureTiming one[3], warm[4];
        FilmStatus status = film_camera_open(&camera, FILM_YUYV, sensor);
        if (status == FILM_OK) status = measure_frames(&camera, false, one, 3);
        if (status == FILM_OK) {
            const FilmCaptureTiming *sample = &one[median_index(one)];
            snprintf(rows[row], sizeof rows[row], "%s OK: first %u, single %u",
                     sensors[sensor], one[0].total_us / 1000, sample->total_us / 1000);
            snprintf(rows[row + 1], sizeof rows[row + 1], "prep %.1f arm %.1f wait %.1f end %.1f",
                     sample->setup_us / 1000.0, sample->arm_us / 1000.0,
                     sample->wait_us / 1000.0, sample->finish_us / 1000.0);
            status = measure_frames(&camera, true, warm, 4);
            size_t used = strlen(rows[row]);
            if (status == FILM_OK) {
                unsigned minimum = warm[1].total_us;
                for (unsigned i = 2; i < 4; ++i)
                    if (warm[i].total_us < minimum) minimum = warm[i].total_us;
                snprintf(rows[row] + used, sizeof rows[row] - used,
                         ", warm %u/%u", minimum / 1000, warm[1 + median_index(warm + 1)].total_us / 1000);
            } else {
                snprintf(rows[row] + used, sizeof rows[row] - used,
                         ", warm %s", film_status_name(status));
            }
        } else {
            snprintf(rows[row], sizeof rows[row], "%s %s 0x%08" PRIx32,
                     sensors[sensor], film_status_name(status), camera.last_result);
        }
        film_camera_close(&camera);
        if (log) fprintf(log, "%s\n%s\n", rows[row], rows[row + 1]);
    }
    if (log) fflush(log);
    FilmFrame preview = {0};
    if (film_mock_capture(&preview) == FILM_OK) show(&preview.source, FILM_601_FULL);
    film_frame_free(&preview);
}

static FilmStatus lut_probe(const FilmFrame *frame, unsigned size, uint64_t *elapsed)
{
    FilmLut lut = {.size = size, .max = {1, 1, 1}};
    if (size) {
        lut.samples = malloc((size_t)size * size * size * sizeof *lut.samples);
        if (!lut.samples) return FILM_NOMEM;
        FilmRgb *sample = lut.samples;
        for (unsigned b = 0; b < size; ++b)
            for (unsigned g = 0; g < size; ++g)
                for (unsigned r = 0; r < size; ++r) {
                    float red = (float)r / (size - 1), blue = (float)b / (size - 1);
                    *sample++ = (FilmRgb){red * red, (float)g / (size - 1), blue * blue};
                }
    }
    FilmImage output = {0};
    uint64_t start = film_3ds_debug_microseconds(NULL);
    FilmStatus status = film_develop(frame, size ? &lut : NULL, &output);
    *elapsed = film_3ds_debug_microseconds(NULL) - start;
    film_image_free(&output);
    film_lut_free(&lut);
    return status;
}

static void gpu_resize_probe(char rows[6][72])
{
    enum { INPUT = 256, OUTPUT = 512, READ_BYTES = OUTPUT * OUTPUT * 4 };
    FilmImage input = {0}, cpu = {0};
    C3D_Tex texture;
    bool texture_ready = C3D_TexInit(&texture, INPUT, INPUT, GPU_RGBA8);
    C3D_RenderTarget *target = C3D_RenderTargetCreate(OUTPUT, OUTPUT, GPU_RB_RGBA8, -1);
    uint8_t *readback = linearMemAlign(READ_BYTES, 0x80);
    FilmStatus status = film_image_alloc(&input, INPUT, INPUT, FILM_RGB24);
    if (!texture_ready || !target || !readback || status != FILM_OK) {
        snprintf(rows[3], sizeof rows[3], "GPU benchmark allocation failed");
        goto cleanup;
    }
    for (unsigned y = 0; y < INPUT; ++y)
        for (unsigned x = 0; x < INPUT; ++x) {
            uint8_t *pixel = input.pixels + (y * INPUT + x) * 3;
            pixel[0] = x;
            pixel[1] = y < INPUT / 2 ? 2 * y : 2 * (INPUT - 1 - y);
            pixel[2] = 80 + x / 4;
        }
    uint64_t start = film_3ds_debug_microseconds(NULL);
    status = film_resize(&input, OUTPUT, OUTPUT, FILM_BILINEAR, &cpu);
    uint64_t cpu_us = film_3ds_debug_microseconds(NULL) - start;
    if (status != FILM_OK) {
        snprintf(rows[3], sizeof rows[3], "CPU resize: %s", film_status_name(status));
        goto cleanup;
    }
    C3D_TexSetFilter(&texture, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&texture, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    start = film_3ds_debug_microseconds(NULL);
    uint8_t *tiles = texture.data;
    for (unsigned y = 0; y < INPUT; ++y)
        for (unsigned x = 0; x < INPUT; ++x) {
            const uint8_t *pixel = input.pixels + (y * INPUT + x) * 3;
            uint8_t *tile = tiles + film_preview_texture_offset(x, INPUT - 1 - y, INPUT) * 4;
            tile[0] = 255;
            tile[1] = pixel[2];
            tile[2] = pixel[1];
            tile[3] = pixel[0];
        }
    C3D_TexFlush(&texture);
    uint64_t upload_us = film_3ds_debug_microseconds(NULL) - start;
    if (R_FAILED(GSPGPU_FlushDataCache(readback, READ_BYTES)) || !C3D_FrameBegin(0)) {
        snprintf(rows[3], sizeof rows[3], "GPU benchmark setup failed");
        goto cleanup;
    }
    start = film_3ds_debug_microseconds(NULL);
    static const Tex3DS_SubTexture sub = {INPUT, INPUT, 0, 1, 1, 0};
    C2D_TargetClear(target, 0);
    C2D_SceneBegin(target);
    C2D_DrawImageAt((C2D_Image){&texture, &sub}, 0, 0, 0, NULL, 2, 2);
    C3D_FrameEnd(0);
    u32 dims = GX_BUFFER_DIM(OUTPUT, OUTPUT);
    C3D_SyncDisplayTransfer(target->frameBuf.colorBuf, dims, (u32 *)readback, dims,
                           GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                           GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
    Result rc = GSPGPU_InvalidateDataCache(readback, READ_BYTES);
    uint64_t gpu_us = film_3ds_debug_microseconds(NULL) - start;
    if (R_FAILED(rc)) {
        snprintf(rows[3], sizeof rows[3], "GPU readback error 0x%08" PRIx32, (uint32_t)rc);
        goto cleanup;
    }
    unsigned max = 0;
    for (unsigned i = 0; i < OUTPUT * OUTPUT; ++i)
        for (unsigned c = 0; c < 3; ++c) {
            unsigned difference = abs((int)readback[i * 4 + 3 - c] - cpu.pixels[i * 3 + c]);
            if (difference > max) max = difference;
        }
    snprintf(rows[3], sizeof rows[3], "Bilinear 256 > 512, CPU %.1f ms", cpu_us / 1000.0);
    snprintf(rows[4], sizeof rows[4], "GPU + read %.1f ms, upload %.1f ms",
             gpu_us / 1000.0, upload_us / 1000.0);
    snprintf(rows[5], sizeof rows[5], "GPU vs CPU max error %u", max);
cleanup:
    if (target) C3D_RenderTargetDelete(target);
    if (texture_ready) C3D_TexDelete(&texture);
    if (readback) linearFree(readback);
    film_image_free(&cpu);
    film_image_free(&input);
}

void film_3ds_acceleration_probe(char rows[6][72], FILE *log)
{
    memset(rows, 0, 6 * sizeof rows[0]);
    FilmFrame frame = {.recipe = film_default_recipe()};
    FilmStatus setup = film_mock_capture(&frame);
    static const unsigned sizes[] = {0, 33, 65};
    for (unsigned i = 0; i < 3; ++i) {
        uint64_t elapsed = 0;
        FilmStatus status = setup == FILM_OK ? lut_probe(&frame, sizes[i], &elapsed) : setup;
        snprintf(rows[i], sizeof rows[i], "VGA CPU LUT %u: %.1f ms (%s)",
                 sizes[i], elapsed / 1000.0, film_status_name(status));
    }
    film_frame_free(&frame);
    gpu_resize_probe(rows);
    if (log) {
        for (unsigned i = 0; i < 6; ++i) fprintf(log, "%s\n", rows[i]);
        fflush(log);
    }
}

void film_3ds_develop_quality_probe(char rows[6][72], FILE *log)
{
    memset(rows, 0, 6 * sizeof rows[0]);
    FilmImage fixture = {0};
    FilmStatus status = film_image_alloc(&fixture, 640, 480, FILM_RGB24);
    if (status != FILM_OK) {
        snprintf(rows[0], sizeof rows[0], "Fixture %s", film_status_name(status));
        return;
    }
    for (unsigned y = 0; y < fixture.height; ++y)
        for (unsigned x = 0; x < fixture.width; ++x) {
            uint8_t *p = fixture.pixels + ((size_t)y * fixture.width + x) * 3;
            p[0] = x * 255 / (fixture.width - 1);
            p[1] = y * 255 / (fixture.height - 1);
            p[2] = ((x / 7) ^ (y / 11)) & 1 ? 220 : 20;
        }
    for (unsigned i = 0; i < 2; ++i) {
        FilmResizeQuality q = {0};
        status = film_3ds_resize_quality(&fixture, i + 3, &q);
        unsigned row = i * 3;
        const char *name = i ? "2x" : "1.5x";
        if (status != FILM_OK || q.gpu_error) {
            snprintf(rows[row], sizeof rows[0], "%s failed after %u tiles: %s", name,
                     q.tiles, status == FILM_OK ? q.gpu_error : film_status_name(status));
        } else {
            snprintf(rows[row], sizeof rows[0], "%s %s max %u p99 %u seam %u",
                     name, q.gpu_accepted ? "PASS" : "CHECK", q.max_error, q.p99_error, q.seam_error);
            snprintf(rows[row + 1], sizeof rows[0],
                     "Sample %u MAE %.2f GPU/CPU %.0f/%.0f ms",
                     q.sample_max, q.mean_error, q.gpu_us / 1000.0, q.cpu_us / 1000.0);
            snprintf(rows[row + 2], sizeof rows[0], "Pixels >4: %u   peak: %u,%u",
                     q.over_four, q.peak_x, q.peak_y);
        }
    }
    film_image_free(&fixture);
    if (log) {
        for (unsigned i = 0; i < 6; ++i) fprintf(log, "%s\n", rows[i]);
        fflush(log);
    }
}

void film_3ds_layer_quality_probe(char rows[6][72], FILE *log)
{
    memset(rows, 0, 6 * sizeof rows[0]);
    for (unsigned i = 0; i < 2; ++i) {
        FilmLayerQuality q;
        unsigned side = 256u << i, row = i * 3;
        const char *error = film_3ds_layer_quality(side, &q);
        if (error) {
            snprintf(rows[row], sizeof rows[0], "%u blend failed: %s", side, error);
            continue;
        }
        snprintf(rows[row], sizeof rows[0], "%u %s max %u  p99 %u  MAE %.2f", side,
                 q.max_error <= 2 && q.p99_error <= 1 ? "PASS" : "CHECK", q.max_error, q.p99_error, q.mean_error);
        snprintf(rows[row + 1], sizeof rows[0], "CPU prepare + upload %.2f ms", q.prepare_us / 1000.0);
        snprintf(rows[row + 2], sizeof rows[0], "GPU + read %.2f / CPU %.2f ms",
                 q.gpu_us / 1000.0, q.cpu_us / 1000.0);
    }
    if (log) {
        for (unsigned i = 0; i < 6; ++i) if (rows[i][0]) fprintf(log, "%s\n", rows[i]);
        fflush(log);
    }
}

static FilmStatus native_median(FilmCamera *camera, FilmImage *image, unsigned *time_us)
{
    FilmCaptureTiming times[3];
    for (unsigned i = 0; i < 3; ++i) {
        FilmStatus status = film_camera_receive(camera, image, false, &times[i]);
        if (status != FILM_OK) return status;
    }
    *time_us = times[median_index(times)].total_us;
    return FILM_OK;
}

static void native_color_probe(const FilmImage *raw, FilmYuv matrix, bool recommended,
                               char rows[6][72], FILE *log)
{
    enum { RGB_BYTES = 640 * 480 * 3, FIRST_FILL = 0xa5, SECOND_FILL = 0x5a };
    static const char *const matrices[] = {"601 full", "601 limited", "709 full", "709 limited"};
    FilmImage rgb = {0}, bgr = {640, 480, FILM_RGB24, linearMemAlign(RGB_BYTES, 0x80)};
    uint64_t start = film_3ds_debug_microseconds(NULL);
    FilmStatus cpu = film_rgb24(raw, matrix, &rgb);
    uint64_t cpu_us = film_3ds_debug_microseconds(NULL) - start;
    uint32_t rc = 0;
    if (bgr.pixels) memset(bgr.pixels, FIRST_FILL, RGB_BYTES);
    start = film_3ds_debug_microseconds(NULL);
    FilmStatus y2r = bgr.pixels ? film_y2r_transfer(raw, matrix, 2, &bgr, &rc) : FILM_NOMEM;
    uint64_t y2r_us = film_3ds_debug_microseconds(NULL) - start;
    snprintf(rows[3], sizeof rows[3], "%s %s | CPU %s %.1f ms",
             recommended ? "CAM" : "Default", matrices[matrix], film_status_name(cpu), cpu_us / 1000.0);
    if (y2r == FILM_OK && cpu == FILM_OK) {
        unsigned max = 0, peak = 0, sum = 0, bad = 0;
        for (unsigned i = 0; i < RGB_BYTES; i += 3)
            for (unsigned c = 0; c < 3; ++c) {
                unsigned error = abs((int)bgr.pixels[i + 2 - c] - rgb.pixels[i + c]);
                if (error > max) { max = error; peak = i / 3; }
                if (error > 4) ++bad;
                sum += error;
            }
        snprintf(rows[4], sizeof rows[4], "Y2R direct %.1f ms | max %u mean %.2f",
                 y2r_us / 1000.0, max, sum / (double)RGB_BYTES);
        uint8_t *first = malloc(RGB_BYTES);
        if (first) {
            memcpy(first, bgr.pixels, RGB_BYTES);
            memset(bgr.pixels, SECOND_FILL, RGB_BYTES);
            y2r = film_y2r_transfer(raw, matrix, 2, &bgr, &rc);
            if (y2r == FILM_OK) {
                unsigned changed = 0, untouched = 0;
                for (unsigned i = 0; i < RGB_BYTES; ++i) {
                    if (first[i] != bgr.pixels[i]) ++changed;
                    if (first[i] == FIRST_FILL && bgr.pixels[i] == SECOND_FILL) ++untouched;
                }
                snprintf(rows[5], sizeof rows[5], ">4:%u diff:%u unwritten:%u y:%u",
                         bad, changed, untouched, peak / 640);
                if (log) fprintf(log, "Y2R peak (%u,%u)\n", peak % 640, peak / 640);
            } else {
                snprintf(rows[5], sizeof rows[5], "Y2R repeat %s 0x%08" PRIx32,
                         film_status_name(y2r), rc);
            }
            free(first);
        } else {
            snprintf(rows[5], sizeof rows[5], "Y2R repeat: no memory");
        }
    } else {
        snprintf(rows[4], sizeof rows[4], "Y2R %s %.1f ms 0x%08" PRIx32,
                 film_status_name(y2r), y2r_us / 1000.0, rc);
    }
    if (bgr.pixels) linearFree(bgr.pixels);
    film_image_free(&rgb);
}

void film_3ds_native_camera_probe(FilmSensor sensor, char rows[6][72], FILE *log,
                                  const char *const sensors[4], void (*show)(const FilmImage *, FilmYuv))
{
    memset(rows, 0, 6 * sizeof rows[0]);
    FilmImage raw = {640, 480, FILM_YUYV, linearMemAlign(640 * 480 * 2, 0x80)};
    if (!raw.pixels) {
        snprintf(rows[0], sizeof rows[0], "CAM DMA allocation failed");
        return;
    }
    FilmCamera camera = {0};
    unsigned us = 0;
    FilmStatus status = film_camera_open(&camera, raw.format, sensor);
    if (status == FILM_OK) status = native_median(&camera, &raw, &us);
    snprintf(rows[0], sizeof rows[0], "%s YUYV default: %s %.1f ms",
             sensors[sensor], film_status_name(status), us / 1000.0);
    if (status == FILM_OK) {
        FilmYuv matrix = FILM_601_FULL;
        bool recommended = film_camera_yuv_matrix(&camera, &matrix) == FILM_OK;
        native_color_probe(&raw, matrix, recommended, rows, log);
        us = 0;
        status = film_camera_request_30fps(&camera);
        if (status == FILM_OK) status = native_median(&camera, &raw, &us);
        snprintf(rows[1], sizeof rows[1], "YUYV request 30 fps: %s %.1f ms",
                 film_status_name(status), us / 1000.0);
    }
    film_camera_close(&camera);
    raw.format = FILM_RGB565_LE;
    us = 0;
    status = film_camera_open(&camera, raw.format, sensor);
    if (status == FILM_OK) status = native_median(&camera, &raw, &us);
    snprintf(rows[2], sizeof rows[2], "CAM RGB565 default: %s %.1f ms",
             film_status_name(status), us / 1000.0);
    film_camera_close(&camera);
    if (status == FILM_OK) show(&raw, FILM_601_FULL);
    linearFree(raw.pixels);
    if (log) {
        for (unsigned i = 0; i < 6; ++i) fprintf(log, "%s\n", rows[i]);
        fflush(log);
    }
}

