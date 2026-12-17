/*
 * avdec_aac, in a plugin named "libav".
 *
 * Discord Phoenix plays a video's AAC audio through GStreamer, and only
 * with gst-libav's avdec_aac or fdkaac's fdkaacdec: it looks the element
 * up by name, and takes it only if its plugin has the matching name and it
 * takes the stream's caps. This element passes those checks. It decodes
 * with libavcodec, or with libfdk-aac when there's no libavcodec with an
 * AAC decoder.
 */

#define _GNU_SOURCE

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codecs.h"

#define MAX_CHANNELS 64
#define AV_CODEC_ID_AAC 0x15002
#define AV_MEDIA_AUDIO 1

/* ------------------------------------------------------------------------
 * libfdk-aac, the fallback. Its decoder downmixes to stereo here, so its
 * output order never matters, and its limiter and its default concealment
 * are off: each holds the sound back (15 ms, and a frame), which would put
 * it behind the picture.
 */

#define FDK_RAW 0
#define FDK_ADTS 2
#define FDK_NOT_ENOUGH_BITS 0x1002
#define FDK_LIMITER 0x04
#define FDK_MAX_OUTPUT_CHANNELS 0x12
#define FDK_CONCEAL 0x100
#define FDK_CONCEAL_NOISE 1
#define FDK_PCM_SAMPLES 65536

static struct {
    void *(*open)(int transport, unsigned layers);
    int (*config_raw)(void *h, unsigned char *conf[], const unsigned length[]);
    int (*fill)(void *h, unsigned char *buf[], const unsigned size[], unsigned *valid);
    int (*decode)(void *h, int16_t *pcm, int size, unsigned flags);
    const int *(*info)(void *h); /* CStreamInfo: sampleRate, frameSize, numChannels */
    int (*set_param)(void *h, int param, int value);
    void (*close)(void *h);
} F;

#define FSYM(field, name) {name, (void **)&F.field}
static const Sym fdk_syms[] = {
    FSYM(open, "aacDecoder_Open"),
    FSYM(config_raw, "aacDecoder_ConfigRaw"),
    FSYM(fill, "aacDecoder_Fill"),
    FSYM(decode, "aacDecoder_DecodeFrame"),
    FSYM(info, "aacDecoder_GetStreamInfo"),
    FSYM(set_param, "aacDecoder_SetParam"),
    FSYM(close, "aacDecoder_Close"),
};
#undef FSYM

enum { BACKEND_NONE, BACKEND_AVCODEC, BACKEND_FDK };
static int backend;
static const void *aac_codec;
char aac_backend_name[96];

static int load_fdk(void)
{
    static const char *files[] = {"libfdk-aac.so.2", "libfdk-aac.so.1", "libfdk-aac.so"};
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        void *lib = dlopen(files[i], RTLD_NOW | RTLD_LOCAL);
        if (!lib)
            continue;
        for (size_t s = 0; s < sizeof fdk_syms / sizeof fdk_syms[0]; s++) {
            if (!(*fdk_syms[s].slot = dlsym(lib, fdk_syms[s].name))) {
                say("%s has no %s", files[i], fdk_syms[s].name);
                return 0;
            }
        }
        snprintf(aac_backend_name, sizeof aac_backend_name, "%s", files[i]);
        backend = BACKEND_FDK;
        return 1;
    }
    say("no libfdk-aac");
    return 0;
}

static int load_aac_avcodec(void)
{
    if (!load_avcodec())
        return 0;
    aac_codec = A.by_name("aac");
    if (!aac_codec)
        aac_codec = A.by_id(AV_CODEC_ID_AAC);
    if (!aac_codec) {
        say("%s has no aac decoder", av_name);
        return 0;
    }
    snprintf(aac_backend_name, sizeof aac_backend_name, "%s", av_name);
    backend = BACKEND_AVCODEC;
    return 1;
}

/* `prefer` is "avcodec" or "fdk" to try only that one, or NULL for both. */
int aac_load(const char *prefer)
{
    if (backend != BACKEND_NONE)
        return 1;
    int av = !prefer || strcmp(prefer, "fdk") != 0;
    int fdk = !prefer || strcmp(prefer, "avcodec") != 0;
    char reason[sizeof why] = "";
    if (av && load_aac_avcodec())
        return 1;
    if (av)
        snprintf(reason, sizeof reason, "%s", why);
    if (fdk && load_fdk())
        return 1;
    if (av && fdk)
        say("%s, no libfdk-aac", reason);
    else if (av)
        say("%s", reason);
    return 0;
}

/* ------------------------------------------------------------------------
 * The element.
 */

typedef struct {
    /* The stream, from the sink caps. */
    int adts;
    unsigned char *config; /* AudioSpecificConfig */
    unsigned config_len;
    /* libavcodec */
    void *ctx, *pkt, *frame;
    /* libfdk-aac */
    void *fdk;
    int16_t *pcm16;
    /* The output format set, and the source channel for each output one. */
    int rate, channels;
    GstAudioChannelPosition pos[MAX_CHANNELS];
    int order[MAX_CHANNELS];
    /* Interleaved F32 samples decoded from the current input buffer. */
    float *out;
    size_t out_cap, filled;
} Dec;

typedef struct {
    GstAudioDecoder parent;
    Dec *d;
} CinderAacDec;

typedef struct {
    GstAudioDecoderClass parent;
} CinderAacDecClass;

static GObjectClass *parent_class;
static GType dec_type;

static GstStaticPadTemplate sink_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("audio/mpeg, mpegversion = (int) { 2, 4 }, "
                                            "stream-format = (string) { raw, adts }"));

static GstStaticPadTemplate src_template =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("audio/x-raw, format = (string) " GST_AUDIO_NE(F32)
                                            ", layout = (string) interleaved, rate = (int) [ 1, MAX ], "
                                            "channels = (int) [ 1, 64 ]"));

static void close_backend(Dec *d)
{
    if (d->frame)
        A.frame_free(&d->frame);
    if (d->pkt)
        A.packet_free(&d->pkt);
    if (d->ctx)
        A.free_context(&d->ctx);
    if (d->fdk)
        F.close(d->fdk);
    d->fdk = NULL;
    d->rate = 0;
    d->channels = 0;
}

static void free_dec(Dec *d)
{
    if (!d)
        return;
    close_backend(d);
    free(d->config);
    free(d->pcm16);
    free(d->out);
    free(d);
}

/* A plain AAC-LC AudioSpecificConfig, for raw caps without codec_data. */
static int make_config(Dec *d, int rate, int channels)
{
    static const int rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    int index = 15;
    for (int i = 0; i < 13; i++)
        if (rates[i] == rate)
            index = i;
    int config = channels >= 1 && channels <= 6 ? channels : channels == 8 ? 7 : 0;
    if (rate <= 0 || config == 0)
        return 0;
    unsigned char *c = malloc(5);
    if (!c)
        return 0;
    uint64_t bits = 2; /* AAC-LC */
    int n = 5;
    bits = (bits << 4) | (unsigned)index;
    n += 4;
    if (index == 15) {
        bits = (bits << 24) | (unsigned)rate;
        n += 24;
    }
    bits = (bits << 4) | (unsigned)config;
    n += 4;
    bits <<= 3; /* 1024-sample frames, no core coder, no extension */
    n += 3;
    unsigned len = (unsigned)(n + 7) / 8;
    bits <<= len * 8 - (unsigned)n;
    for (unsigned i = 0; i < len; i++)
        c[i] = (unsigned char)(bits >> (8 * (len - 1 - i)));
    d->config = c;
    d->config_len = len;
    return 1;
}

static int open_avcodec(Dec *d)
{
    unsigned char *par = A.par_alloc();
    if (!par)
        return 0;
    *(int *)(par + PAR_TYPE) = AV_MEDIA_AUDIO;
    *(int *)(par + PAR_ID) = AV_CODEC_ID_AAC;
    if (d->config_len && !d->adts) {
        unsigned char *extra = A.mallocz(d->config_len + AV_PADDING);
        if (!extra) {
            A.par_free((void **)&par);
            return 0;
        }
        memcpy(extra, d->config, d->config_len);
        *(unsigned char **)(par + PAR_EXTRA) = extra;
        *(int *)(par + PAR_EXTRA_SIZE) = (int)d->config_len;
    }
    d->ctx = A.alloc_context(aac_codec);
    int ok = d->ctx && A.par_to_context(d->ctx, par) >= 0 && A.open(d->ctx, aac_codec, NULL) >= 0;
    A.par_free((void **)&par);
    if (ok) {
        d->pkt = A.packet_alloc();
        d->frame = A.frame_alloc();
        ok = d->pkt && d->frame;
    }
    if (!ok)
        close_backend(d);
    return ok;
}

static int open_fdk(Dec *d)
{
    d->fdk = F.open(d->adts ? FDK_ADTS : FDK_RAW, 1);
    if (!d->fdk)
        return 0;
    if (!d->adts) {
        unsigned char *conf = d->config;
        unsigned len = d->config_len;
        if (F.config_raw(d->fdk, &conf, &len) != 0) {
            close_backend(d);
            return 0;
        }
    }
    F.set_param(d->fdk, FDK_MAX_OUTPUT_CHANNELS, 2);
    F.set_param(d->fdk, FDK_LIMITER, 0);
    F.set_param(d->fdk, FDK_CONCEAL, FDK_CONCEAL_NOISE);
    if (!d->pcm16)
        d->pcm16 = malloc(FDK_PCM_SAMPLES * sizeof(int16_t));
    if (!d->pcm16) {
        close_backend(d);
        return 0;
    }
    return 1;
}

static int open_backend(Dec *d)
{
    return backend == BACKEND_AVCODEC ? open_avcodec(d) : open_fdk(d);
}

static GstAudioChannelPosition position_of(int channel)
{
    static const GstAudioChannelPosition known[] = {
        GST_AUDIO_CHANNEL_POSITION_FRONT_LEFT,
        GST_AUDIO_CHANNEL_POSITION_FRONT_RIGHT,
        GST_AUDIO_CHANNEL_POSITION_FRONT_CENTER,
        GST_AUDIO_CHANNEL_POSITION_LFE1,
        GST_AUDIO_CHANNEL_POSITION_REAR_LEFT,
        GST_AUDIO_CHANNEL_POSITION_REAR_RIGHT,
        GST_AUDIO_CHANNEL_POSITION_FRONT_LEFT_OF_CENTER,
        GST_AUDIO_CHANNEL_POSITION_FRONT_RIGHT_OF_CENTER,
        GST_AUDIO_CHANNEL_POSITION_REAR_CENTER,
        GST_AUDIO_CHANNEL_POSITION_SIDE_LEFT,
        GST_AUDIO_CHANNEL_POSITION_SIDE_RIGHT,
        GST_AUDIO_CHANNEL_POSITION_TOP_CENTER,
        GST_AUDIO_CHANNEL_POSITION_TOP_FRONT_LEFT,
        GST_AUDIO_CHANNEL_POSITION_TOP_FRONT_CENTER,
        GST_AUDIO_CHANNEL_POSITION_TOP_FRONT_RIGHT,
        GST_AUDIO_CHANNEL_POSITION_TOP_REAR_LEFT,
        GST_AUDIO_CHANNEL_POSITION_TOP_REAR_CENTER,
        GST_AUDIO_CHANNEL_POSITION_TOP_REAR_RIGHT,
    };
    /* libavutil's AVChannel numbers. */
    if (channel >= 0 && channel < (int)(sizeof known / sizeof known[0]))
        return known[channel];
    switch (channel) {
    case 31: return GST_AUDIO_CHANNEL_POSITION_WIDE_LEFT;
    case 32: return GST_AUDIO_CHANNEL_POSITION_WIDE_RIGHT;
    case 33: return GST_AUDIO_CHANNEL_POSITION_SURROUND_LEFT;
    case 34: return GST_AUDIO_CHANNEL_POSITION_SURROUND_RIGHT;
    case 35: return GST_AUDIO_CHANNEL_POSITION_LFE2;
    case 36: return GST_AUDIO_CHANNEL_POSITION_TOP_SIDE_LEFT;
    case 37: return GST_AUDIO_CHANNEL_POSITION_TOP_SIDE_RIGHT;
    case 38: return GST_AUDIO_CHANNEL_POSITION_BOTTOM_FRONT_CENTER;
    case 39: return GST_AUDIO_CHANNEL_POSITION_BOTTOM_FRONT_LEFT;
    case 40: return GST_AUDIO_CHANNEL_POSITION_BOTTOM_FRONT_RIGHT;
    default: return GST_AUDIO_CHANNEL_POSITION_NONE;
    }
}

/*
 * Sets the output format for `channels` channels at `rate`, where source
 * channel i is libavutil channel ids[i] (ids NULL when unknown). GStreamer
 * wants positioned channels in its own order, so the output is sorted by
 * position and d->order maps each output channel to its source channel.
 * Unknown or repeated positions make the output unpositioned, in source
 * order.
 */
static int set_output(CinderAacDec *self, int rate, int channels, const int *ids)
{
    Dec *d = self->d;
    GstAudioChannelPosition pos[MAX_CHANNELS];
    int order[MAX_CHANNELS];
    if (rate <= 0 || channels < 1 || channels > MAX_CHANNELS)
        return 0;
    for (int i = 0; i < channels; i++) {
        pos[i] = ids ? position_of(ids[i]) : GST_AUDIO_CHANNEL_POSITION_NONE;
        order[i] = i;
    }
    if (channels == 1) {
        pos[0] = GST_AUDIO_CHANNEL_POSITION_MONO;
    } else if (channels == 2 && !ids) {
        pos[0] = GST_AUDIO_CHANNEL_POSITION_FRONT_LEFT;
        pos[1] = GST_AUDIO_CHANNEL_POSITION_FRONT_RIGHT;
    } else {
        uint64_t seen = 0;
        int ok = 1;
        for (int i = 0; i < channels && ok; i++) {
            if (pos[i] < 0 || (seen >> pos[i]) & 1)
                ok = 0;
            else
                seen |= 1ull << pos[i];
        }
        if (ok) {
            for (int i = 1; i < channels; i++) {
                for (int j = i; j > 0 && pos[j - 1] > pos[j]; j--) {
                    GstAudioChannelPosition p = pos[j];
                    pos[j] = pos[j - 1];
                    pos[j - 1] = p;
                    int o = order[j];
                    order[j] = order[j - 1];
                    order[j - 1] = o;
                }
            }
        } else {
            for (int i = 0; i < channels; i++)
                pos[i] = GST_AUDIO_CHANNEL_POSITION_NONE;
        }
    }
    if (d->rate == rate && d->channels == channels && memcmp(d->pos, pos, sizeof pos[0] * (size_t)channels) == 0 &&
        memcmp(d->order, order, sizeof order[0] * (size_t)channels) == 0)
        return 1;
    GstAudioInfo info;
    G.info_init(&info);
    G.info_set_format(&info, GST_AUDIO_FORMAT_F32, rate, channels, pos);
    if (!G.set_output_format(&self->parent, &info))
        return 0;
    d->rate = rate;
    d->channels = channels;
    memcpy(d->pos, pos, sizeof pos[0] * (size_t)channels);
    memcpy(d->order, order, sizeof order[0] * (size_t)channels);
    return 1;
}

static float sample(const unsigned char *p, int format, size_t k)
{
    switch (format) {
    case 0: return ((float)p[k] - 128.0f) / 128.0f;
    case 1: return (float)((const int16_t *)p)[k] / 32768.0f;
    case 2: return (float)((double)((const int32_t *)p)[k] / 2147483648.0);
    case 3: return ((const float *)p)[k];
    default: return (float)((const double *)p)[k];
    }
}

/*
 * Appends `samples` samples per channel to d->out, as interleaved F32 in
 * output order. `format` is libavutil's sample format: 0 to 4 interleaved
 * u8, s16, s32, flt and dbl, 5 to 9 the same planar.
 */
static int append(Dec *d, const unsigned char *const *planes, int format, int samples)
{
    if (format < 0 || format > 9 || samples < 0)
        return 0;
    size_t channels = (size_t)d->channels;
    size_t need = (d->filled + (size_t)samples) * channels;
    if (need > d->out_cap) {
        size_t cap = need * 2;
        float *out = realloc(d->out, cap * sizeof *out);
        if (!out)
            return 0;
        d->out = out;
        d->out_cap = cap;
    }
    int planar = format >= 5;
    int base = planar ? format - 5 : format;
    float *o = d->out + d->filled * channels;
    for (size_t c = 0; c < channels; c++) {
        size_t src = (size_t)d->order[c];
        const unsigned char *p = planar ? planes[src] : planes[0];
        for (size_t i = 0; i < (size_t)samples; i++)
            o[i * channels + c] = sample(p, base, planar ? i : i * channels + src);
    }
    d->filled += (size_t)samples;
    return 1;
}

/* The channels libavcodec gives for the stream now: ids[i] is source
 * channel i's AVChannel, or -1. Gives the channel count, 0 if unknown. */
static int avcodec_channels(void *ctx, int *ids)
{
    int channels = 0;
    for (int i = 0; i < MAX_CHANNELS; i++)
        ids[i] = -1;
    if (A.opt_layout) {
        struct av_layout layout;
        memset(&layout, 0, sizeof layout);
        if (A.opt_layout(ctx, "ch_layout", 0, &layout) < 0)
            return 0;
        channels = layout.nb_channels;
        for (int i = 0; i < channels && i < MAX_CHANNELS; i++)
            ids[i] = A.layout_channel(&layout, (unsigned)i);
        A.layout_uninit(&layout);
        return channels;
    }
    int64_t n = 0, mask = 0;
    if (A.opt_int(ctx, "ac", 0, &n) < 0 || n <= 0 || n > MAX_CHANNELS)
        return 0;
    channels = (int)n;
    if (A.opt_int(ctx, "channel_layout", 0, &mask) < 0)
        return channels;
    int bits[64], set = 0;
    for (int bit = 0; bit < 64; bit++)
        if (((uint64_t)mask >> bit) & 1)
            bits[set++] = bit;
    if (set == channels)
        memcpy(ids, bits, sizeof bits[0] * (size_t)set);
    return channels;
}

/* Takes one decoded AVFrame into d->out. */
static int avcodec_frame(CinderAacDec *self)
{
    Dec *d = self->d;
    unsigned char *frame = d->frame;
    int64_t rate = 0;
    int ids[MAX_CHANNELS];
    if (A.opt_int(d->ctx, "ar", 0, &rate) < 0)
        return 0;
    int channels = avcodec_channels(d->ctx, ids);
    int known = 0;
    for (int i = 0; i < channels && i < MAX_CHANNELS; i++)
        known += ids[i] >= 0;
    int was_rate = d->rate, was_channels = d->channels;
    if (!set_output(self, (int)rate, channels, known ? ids : NULL))
        return 0;
    /* Samples of an earlier format in this buffer can't go out with it. */
    if (d->rate != was_rate || d->channels != was_channels)
        d->filled = 0;
    const unsigned char *const *planes = *(const unsigned char *const **)(frame + FRAME_EXTENDED);
    return append(d, planes, *(int *)(frame + FRAME_FORMAT), *(int *)(frame + FRAME_SAMPLES));
}

/* Decodes one input buffer into d->out. 1 when it decoded, 0 on a decode
 * error, -1 when the output format couldn't be set. */
static int decode_avcodec(CinderAacDec *self, const unsigned char *data, size_t size)
{
    Dec *d = self->d;
    unsigned char *pkt = d->pkt;
    *(void **)(pkt + PKT_BUF) = NULL;
    *(const unsigned char **)(pkt + PKT_DATA) = data;
    *(int *)(pkt + PKT_SIZE) = (int)size;
    int sent = 0, result = 1;
    for (int tries = 0; tries < 2 && !sent; tries++) {
        int rc = A.send_packet(d->ctx, pkt);
        if (rc >= 0)
            sent = 1;
        else if (rc != AV_EAGAIN)
            result = 0;
        for (;;) {
            rc = A.receive_frame(d->ctx, d->frame);
            if (rc == AV_EAGAIN || rc == AV_EOF)
                break;
            if (rc < 0) {
                result = 0;
                break;
            }
            int ok = avcodec_frame(self);
            A.frame_unref(d->frame);
            if (!ok) {
                result = -1;
                break;
            }
        }
        if (result != 1)
            break;
    }
    *(const unsigned char **)(pkt + PKT_DATA) = NULL;
    *(int *)(pkt + PKT_SIZE) = 0;
    return result;
}

static int decode_fdk(CinderAacDec *self, const unsigned char *data, size_t size)
{
    Dec *d = self->d;
    if (!d->fdk && !open_fdk(d))
        return 0;
    size_t at = 0;
    while (at < size) {
        unsigned char *p = (unsigned char *)data + at;
        unsigned n = (unsigned)(size - at), valid = n;
        if (F.fill(d->fdk, &p, &n, &valid) != 0)
            return 0;
        at += n - valid;
        for (;;) {
            int err = F.decode(d->fdk, d->pcm16, FDK_PCM_SAMPLES, 0);
            if (err == FDK_NOT_ENOUGH_BITS)
                break;
            if (err != 0)
                return 0;
            const int *info = F.info(d->fdk);
            int was_rate = d->rate, was_channels = d->channels;
            if (!info || !set_output(self, info[0], info[2], NULL))
                return -1;
            if (d->rate != was_rate || d->channels != was_channels)
                d->filled = 0;
            const unsigned char *planes[1] = {(const unsigned char *)d->pcm16};
            if (info[1] * info[2] > FDK_PCM_SAMPLES || !append(d, planes, 1, info[1]))
                return 0;
        }
        if (valid == n)
            break;
    }
    return 1;
}

static gboolean dec_start(GstAudioDecoder *dec)
{
    CinderAacDec *self = (CinderAacDec *)dec;
    free_dec(self->d);
    self->d = calloc(1, sizeof(Dec));
    return self->d != NULL;
}

static gboolean dec_stop(GstAudioDecoder *dec)
{
    CinderAacDec *self = (CinderAacDec *)dec;
    free_dec(self->d);
    self->d = NULL;
    return TRUE;
}

static gboolean dec_set_format(GstAudioDecoder *dec, GstCaps *caps)
{
    CinderAacDec *self = (CinderAacDec *)dec;
    Dec *d = self->d;
    if (!d)
        return FALSE;
    GstStructure *s = G.caps_structure(caps, 0);
    const gchar *format = G.structure_string(s, "stream-format");
    gint rate = 0, channels = 0;
    G.structure_int(s, "rate", &rate);
    G.structure_int(s, "channels", &channels);
    if (format && strcmp(format, "raw") != 0 && strcmp(format, "adts") != 0)
        return FALSE;
    close_backend(d);
    free(d->config);
    d->config = NULL;
    d->config_len = 0;
    d->adts = format && strcmp(format, "adts") == 0;
    const GValue *v = G.structure_value(s, "codec_data");
    if (v && G_VALUE_TYPE(v) == G.buffer_type()) {
        GstBuffer *buffer = G.value_boxed(v);
        GstMapInfo map;
        if (buffer && G.buffer_map(buffer, &map, GST_MAP_READ)) {
            if (map.size > 0 && (d->config = malloc(map.size)) != NULL) {
                memcpy(d->config, map.data, map.size);
                d->config_len = (unsigned)map.size;
            }
            G.buffer_unmap(buffer, &map);
        }
    }
    if (!d->adts && !d->config && !make_config(d, rate, channels))
        return FALSE;
    return open_backend(d);
}

static GstFlowReturn decode_error(GstAudioDecoder *dec, const char *reason)
{
    char text[160];
    snprintf(text, sizeof text, "%s could not decode an AAC frame (%s)", aac_backend_name, reason);
    GstFlowReturn ret = G.adecoder_error(dec, 1, G.stream_error(), GST_STREAM_ERROR_DECODE, NULL, G.strdup(text),
                                         __FILE__, __func__, __LINE__);
    if (ret == GST_FLOW_OK)
        ret = G.afinish_frame(dec, NULL, 1);
    return ret;
}

static GstFlowReturn dec_handle_frame(GstAudioDecoder *dec, GstBuffer *buffer)
{
    CinderAacDec *self = (CinderAacDec *)dec;
    Dec *d = self->d;
    /* Neither decoder holds frames back, so draining has nothing to give. */
    if (!buffer)
        return GST_FLOW_OK;
    if (!d || (!d->ctx && !d->fdk && !open_backend(d)))
        return GST_FLOW_NOT_NEGOTIATED;
    GstMapInfo map;
    if (!G.buffer_map(buffer, &map, GST_MAP_READ))
        return GST_FLOW_ERROR;
    d->filled = 0;
    int got = backend == BACKEND_AVCODEC ? decode_avcodec(self, map.data, map.size)
                                         : decode_fdk(self, map.data, map.size);
    G.buffer_unmap(buffer, &map);
    if (got < 0)
        return GST_FLOW_NOT_NEGOTIATED;
    if (got == 0)
        return decode_error(dec, "bad data");
    if (d->filled == 0)
        return G.afinish_frame(dec, NULL, 1);
    size_t bytes = d->filled * (size_t)d->channels * sizeof(float);
    GstBuffer *out = G.allocate_output(dec, bytes);
    if (!out)
        return GST_FLOW_ERROR;
    GstMapInfo w;
    if (!G.buffer_map(out, &w, GST_MAP_WRITE)) {
        G.mini_object_unref(out);
        return GST_FLOW_ERROR;
    }
    memcpy(w.data, d->out, bytes);
    G.buffer_unmap(out, &w);
    return G.afinish_frame(dec, out, 1);
}

static void dec_flush(GstAudioDecoder *dec, gboolean hard)
{
    (void)hard;
    Dec *d = ((CinderAacDec *)dec)->d;
    if (!d)
        return;
    if (d->ctx)
        A.flush(d->ctx);
    /* libfdk-aac reopens on the next buffer. */
    if (d->fdk) {
        F.close(d->fdk);
        d->fdk = NULL;
    }
}

static void dec_finalize(GObject *object)
{
    CinderAacDec *self = (CinderAacDec *)object;
    free_dec(self->d);
    self->d = NULL;
    parent_class->finalize(object);
}

static void dec_class_init(gpointer klass, gpointer data)
{
    (void)data;
    GObjectClass *object_class = klass;
    GstElementClass *element_class = klass;
    GstAudioDecoderClass *decoder_class = klass;
    parent_class = G.class_peek_parent(klass);
    object_class->finalize = dec_finalize;
    G.set_metadata(element_class, "AAC audio decoder", "Codec/Decoder/Audio",
                   "Decodes AAC with libavcodec or libfdk-aac, opened when GStreamer starts", "Cinder");
    G.add_template(element_class, &sink_template);
    G.add_template(element_class, &src_template);
    decoder_class->start = dec_start;
    decoder_class->stop = dec_stop;
    decoder_class->set_format = dec_set_format;
    decoder_class->handle_frame = dec_handle_frame;
    decoder_class->flush = dec_flush;
}

static void dec_init(GTypeInstance *instance, gpointer klass)
{
    (void)klass;
    CinderAacDec *self = (CinderAacDec *)instance;
    self->d = NULL;
    G.adefault_acceptcaps(&self->parent, TRUE);
    GST_PAD_SET_ACCEPT_TEMPLATE(GST_AUDIO_DECODER_SINK_PAD(self));
}

int aac_register_type(void)
{
    if (dec_type)
        return 1;
    GTypeInfo info;
    memset(&info, 0, sizeof info);
    info.class_size = sizeof(CinderAacDecClass);
    info.class_init = dec_class_init;
    info.instance_size = sizeof(CinderAacDec);
    info.instance_init = dec_init;
    dec_type = G.type_register(G.adec_type(), "CinderAacDec", &info, 0);
    if (!dec_type)
        say("cannot register the CinderAacDec type");
    return dec_type != 0;
}

gboolean aac_plugin_init(GstPlugin *plugin)
{
    return G.element_register(plugin, "avdec_aac", GST_RANK_PRIMARY, dec_type);
}
