/*
 * v4l2slh265dec, in a plugin named "v4l2codecs": an H.265 decoder on
 * libavcodec, under the name of GStreamer's V4L2 stateless one.
 *
 * Discord Phoenix decodes H.265 only with hardware decoders it knows by
 * element and plugin name: vah265dec (va), nvh265dec and nvh265sldec
 * (nvcodec), vulkanh265dec (vulkan), v4l2slh265dec (v4l2codecs) and
 * vaapih265dec (vaapi). When GStreamer starts it ranks every other video
 * decoder to none, gst-libav's avdec_h265 too, so a computer without one
 * of those plays no H.265. Of those names, v4l2slh265dec is the one that
 * asks for nothing more: Phoenix ranks the v4l2codecs plugin's elements
 * 128 whatever they are, probes no device for them, and puts nothing but
 * h265parse in front and its appsink behind. The real element is only on
 * boards with a V4L2 stateless decoder, and when GStreamer has it (or any
 * of the others but vulkanh265dec) this one isn't registered.
 *
 * Phoenix's appsink takes system-memory NV12 or P010_10LE, so pictures
 * come out as NV12 when they have 8 bits and as P010_10LE when they have
 * more (NV12 if downstream takes nothing else). 4:2:2 and 4:4:4 chroma is
 * averaged down to 4:2:0, 12 bits keep all their bits in P010's 16, and
 * monochrome gets grey chroma.
 */

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "codecs.h"

/* libavcodec's frame threads. Each holds a picture back, and Phoenix gives
 * up on a stream with no picture after 24 access units. */
#define MAX_THREADS 8
/* A frame this far behind the newest picture in decode order, still with
 * no picture, never gets one: libavcodec skipped it (the RASL pictures
 * after a seek, or broken data). */
#define GHOST_AGE 64

static const void *hevc_codec;

int h265_load(void)
{
    if (hevc_codec)
        return 1;
    if (!load_avcodec())
        return 0;
    if (!av_video) {
        say("%s has no av_get_pix_fmt_name or av_dict_set", av_name);
        return 0;
    }
    hevc_codec = A.by_name("hevc");
    if (!hevc_codec) {
        say("%s has no hevc decoder", av_name);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------------
 * Pictures.
 */

/* A libavutil planar YUV format. */
typedef struct {
    int sx, sy; /* 1 when chroma has half the width, half the height */
    int depth;  /* bits per sample, 8 to 16, in 16-bit words past 8 */
    int gray;   /* no chroma */
} Layout;

/* The layout of the format libavutil names `name`: yuv420p, yuvj444p,
 * yuv422p10le, gray12le, yuva420p (its alpha left out) and the like. */
static int layout_of(const char *name, Layout *l)
{
    if (!name)
        return 0;
    memset(l, 0, sizeof *l);
    const char *p = name;
    if (strncmp(p, "gray", 4) == 0) {
        l->gray = 1;
        p += 4;
    } else {
        if (strncmp(p, "yuvj", 4) == 0 || strncmp(p, "yuva", 4) == 0)
            p += 4;
        else if (strncmp(p, "yuv", 3) == 0)
            p += 3;
        else
            return 0;
        if (strncmp(p, "420p", 4) == 0)
            l->sx = l->sy = 1;
        else if (strncmp(p, "422p", 4) == 0)
            l->sx = 1;
        else if (strncmp(p, "440p", 4) == 0)
            l->sy = 1;
        else if (strncmp(p, "444p", 4) != 0)
            return 0;
        p += 4;
    }
    l->depth = 8;
    if (*p == 0)
        return 1;
    char *end;
    long depth = strtol(p, &end, 10);
    if (end == p || strcmp(end, "le") != 0 || depth < 9 || depth > 16)
        return 0;
    l->depth = (int)depth;
    return 1;
}

typedef struct {
    int in16, out16;
    unsigned max; /* the largest input sample */
    int up;       /* to 16 bits */
    int down;     /* to 8 bits */
} Scale;

static inline unsigned get(const unsigned char *row, int in16, int x)
{
    return in16 ? ((const uint16_t *)row)[x] : row[x];
}

static inline void put(unsigned char *row, const Scale *s, int x, unsigned v)
{
    if (v > s->max)
        v = s->max;
    if (s->out16) {
        ((uint16_t *)row)[x] = (uint16_t)(v << s->up);
    } else {
        if (s->down)
            v = (v + (1u << (s->down - 1))) >> s->down;
        row[x] = (unsigned char)(v > 255 ? 255 : v);
    }
}

/*
 * Writes the decoded picture (planes src, strides stride, `width` by
 * `height`) into `out`, mapped NV12 or P010_10LE.
 */
static void convert(const unsigned char *const *src, const int *stride, const Layout *l, int width, int height,
                    GstVideoFrame *out, int out16)
{
    Scale s = {
        .in16 = l->depth > 8,
        .out16 = out16,
        .max = (1u << l->depth) - 1,
        .up = out16 ? 16 - l->depth : 0,
        .down = out16 ? 0 : l->depth - 8,
    };
    unsigned char *luma = GST_VIDEO_FRAME_PLANE_DATA(out, 0);
    int luma_stride = GST_VIDEO_FRAME_PLANE_STRIDE(out, 0);
    for (int y = 0; y < height; y++) {
        const unsigned char *row = src[0] + (ptrdiff_t)y * stride[0];
        unsigned char *o = luma + (size_t)y * (size_t)luma_stride;
        if (!s.in16 && !out16) {
            memcpy(o, row, (size_t)width);
        } else {
            for (int x = 0; x < width; x++)
                put(o, &s, x, get(row, s.in16, x));
        }
    }

    unsigned char *chroma = GST_VIDEO_FRAME_PLANE_DATA(out, 1);
    int chroma_stride = GST_VIDEO_FRAME_PLANE_STRIDE(out, 1);
    int cw = (width + 1) / 2, ch = (height + 1) / 2;
    if (l->gray) {
        for (int y = 0; y < ch; y++) {
            unsigned char *o = chroma + (size_t)y * (size_t)chroma_stride;
            for (int x = 0; x < 2 * cw; x++)
                put(o, &s, x, 1u << (l->depth - 1));
        }
        return;
    }
    /* The source chroma planes' size. */
    int sw = l->sx ? (width + 1) >> 1 : width;
    int sh = l->sy ? (height + 1) >> 1 : height;
    for (int y = 0; y < ch; y++) {
        int r0 = l->sy ? y : 2 * y;
        int r1 = l->sy || r0 + 1 >= sh ? r0 : r0 + 1;
        const unsigned char *u0 = src[1] + (ptrdiff_t)r0 * stride[1], *u1 = src[1] + (ptrdiff_t)r1 * stride[1];
        const unsigned char *v0 = src[2] + (ptrdiff_t)r0 * stride[2], *v1 = src[2] + (ptrdiff_t)r1 * stride[2];
        unsigned char *o = chroma + (size_t)y * (size_t)chroma_stride;
        if (l->sx && l->sy) {
            for (int x = 0; x < cw; x++) {
                put(o, &s, 2 * x, get(u0, s.in16, x));
                put(o, &s, 2 * x + 1, get(v0, s.in16, x));
            }
            continue;
        }
        for (int x = 0; x < cw; x++) {
            int c0 = l->sx ? x : 2 * x;
            int c1 = l->sx || c0 + 1 >= sw ? c0 : c0 + 1;
            unsigned u = get(u0, s.in16, c0) + get(u0, s.in16, c1) + get(u1, s.in16, c0) + get(u1, s.in16, c1);
            unsigned v = get(v0, s.in16, c0) + get(v0, s.in16, c1) + get(v1, s.in16, c0) + get(v1, s.in16, c1);
            put(o, &s, 2 * x, (u + 2) >> 2);
            put(o, &s, 2 * x + 1, (v + 2) >> 2);
        }
    }
}

/* ------------------------------------------------------------------------
 * The element.
 */

typedef struct {
    void *ctx, *pkt, *frame;
    GstVideoCodecState *input, *output;
    int format; /* the AVFrame format `layout` is for, or -1 */
    Layout layout;
    /* What the output state was set to. */
    int width, height;
    GstVideoFormat out_format;
    int no_p010; /* downstream refused P010_10LE */
} VDec;

typedef struct {
    GstVideoDecoder parent;
    VDec *d;
} CinderH265Dec;

typedef struct {
    GstVideoDecoderClass parent;
} CinderH265DecClass;

static GObjectClass *parent_class;
static GType dec_type;

static GstStaticPadTemplate sink_template =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("video/x-h265, stream-format = (string) byte-stream, "
                                            "alignment = (string) au"));

static GstStaticPadTemplate src_template =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS,
                            GST_STATIC_CAPS("video/x-raw, format = (string) { NV12, P010_10LE }, "
                                            "width = (int) [ 1, MAX ], height = (int) [ 1, MAX ], "
                                            "framerate = (fraction) [ 0/1, MAX ]"));

static void close_codec(VDec *d)
{
    if (d->frame)
        A.frame_free(&d->frame);
    if (d->pkt)
        A.packet_free(&d->pkt);
    if (d->ctx)
        A.free_context(&d->ctx);
}

static void forget_output(VDec *d)
{
    if (d->output)
        G.state_unref(d->output);
    d->output = NULL;
    d->width = d->height = 0;
}

static void free_dec(VDec *d)
{
    if (!d)
        return;
    close_codec(d);
    forget_output(d);
    if (d->input)
        G.state_unref(d->input);
    free(d);
}

static int open_codec(VDec *d)
{
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    char threads[16];
    snprintf(threads, sizeof threads, "%ld", cpus < 1 ? 1 : cpus > MAX_THREADS ? MAX_THREADS : cpus);
    d->ctx = A.alloc_context(hevc_codec);
    if (!d->ctx)
        return 0;
    void *options = NULL;
    A.dict_set(&options, "threads", threads, 0);
    int ok = A.open(d->ctx, hevc_codec, &options) >= 0;
    A.dict_free(&options);
    if (ok) {
        d->pkt = A.packet_alloc();
        d->frame = A.frame_alloc();
        ok = d->pkt && d->frame;
    }
    if (!ok)
        close_codec(d);
    return ok;
}

static GstFlowReturn decode_error(GstVideoDecoder *dec, int rc)
{
    char text[160];
    snprintf(text, sizeof text, "%s could not decode an H.265 picture (error %d)", av_name, rc);
    return G.vdecoder_error(dec, 1, G.stream_error(), GST_STREAM_ERROR_DECODE, NULL, G.strdup(text), __FILE__,
                            __func__, __LINE__);
}

/* Whether what's linked after `dec` takes P010_10LE, or nothing is. */
static int takes_p010(GstVideoDecoder *dec)
{
    GstCaps *allowed = G.allowed_caps(dec->srcpad);
    if (!allowed)
        return 1;
    GstCaps *p010 = G.caps_from_string("video/x-raw, format=(string)P010_10LE");
    int takes = !p010 || G.caps_can_intersect(allowed, p010);
    if (p010)
        G.mini_object_unref(p010);
    G.mini_object_unref(allowed);
    return takes;
}

/* Sets the output state for the picture in d->frame, if it changed. */
static GstFlowReturn set_output(CinderH265Dec *self)
{
    VDec *d = self->d;
    const unsigned char *f = d->frame;
    int format = *(const int *)(f + FRAME_FORMAT);
    int width = *(const int *)(f + FRAME_WIDTH);
    int height = *(const int *)(f + FRAME_HEIGHT);
    if (format != d->format) {
        const char *name = A.pix_fmt_name(format);
        if (!layout_of(name, &d->layout)) {
            char text[160];
            snprintf(text, sizeof text, "%s gives H.265 pictures in %s, which this decoder can't output", av_name,
                     name ? name : "an unknown format");
            G.message_full((GstElement *)self, GST_MESSAGE_ERROR, G.stream_error(), GST_STREAM_ERROR_FORMAT,
                           G.strdup(text), NULL, __FILE__, __func__, __LINE__);
            d->format = -1;
            return GST_FLOW_NOT_NEGOTIATED;
        }
        d->format = format;
    }
    if (width < 1 || height < 1)
        return GST_FLOW_ERROR;
    GstVideoFormat want = d->layout.depth > 8 && !d->no_p010 ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12;
    if (d->output && d->width == width && d->height == height && d->out_format == want)
        return GST_FLOW_OK;
    /* Setting caps downstream refuses only fails at the next buffer, so ask
     * first. */
    if (want == GST_VIDEO_FORMAT_P010_10LE && !takes_p010(&self->parent)) {
        d->no_p010 = 1;
        want = GST_VIDEO_FORMAT_NV12;
    }
    for (;;) {
        forget_output(d);
        d->output = G.set_output_state(&self->parent, want, (guint)width, (guint)height, d->input);
        if (d->output && G.negotiate(&self->parent))
            break;
        if (want != GST_VIDEO_FORMAT_P010_10LE) {
            forget_output(d);
            return GST_FLOW_NOT_NEGOTIATED;
        }
        d->no_p010 = 1;
        want = GST_VIDEO_FORMAT_NV12;
    }
    d->width = width;
    d->height = height;
    d->out_format = want;
    return GST_FLOW_OK;
}

/* Lets go of frames that will never get a picture, older than `newest`. */
static void drop_ghosts(GstVideoDecoder *dec, guint32 newest)
{
    GList *frames = G.get_frames(dec);
    for (GList *l = frames; l; l = l->next) {
        GstVideoCodecFrame *f = l->data;
        if (!f->output_buffer && (gint32)(newest - f->system_frame_number) > GHOST_AGE)
            G.release_frame(dec, f);
        else
            G.codec_frame_unref(f);
    }
    G.list_free(frames);
}

/* Sends the picture in d->frame out, with its frame: the one whose
 * system_frame_number went in as its packet's pts. */
static GstFlowReturn output(CinderH265Dec *self)
{
    GstVideoDecoder *dec = &self->parent;
    VDec *d = self->d;
    const unsigned char *f = d->frame;
    int64_t number = *(const int64_t *)(f + FRAME_PTS);
    GstVideoCodecFrame *frame = number >= 0 && number <= INT32_MAX ? G.get_frame(dec, (int)number) : NULL;
    if (!frame)
        return GST_FLOW_OK;
    GstFlowReturn ret = set_output(self);
    if (ret == GST_FLOW_OK)
        ret = G.allocate_output_frame(dec, frame);
    if (ret != GST_FLOW_OK) {
        G.release_frame(dec, frame);
        return ret;
    }
    GstVideoFrame out;
    if (!G.frame_map(&out, &d->output->info, frame->output_buffer, GST_MAP_WRITE)) {
        G.release_frame(dec, frame);
        return GST_FLOW_ERROR;
    }
    convert((const unsigned char *const *)(f + FRAME_DATA), (const int *)(f + FRAME_LINESIZE), &d->layout, d->width,
            d->height, &out, d->out_format == GST_VIDEO_FORMAT_P010_10LE);
    G.frame_unmap(&out);
    drop_ghosts(dec, frame->system_frame_number);
    return G.vfinish_frame(dec, frame);
}

/* Sends out every picture libavcodec has ready. */
static GstFlowReturn receive(CinderH265Dec *self)
{
    VDec *d = self->d;
    for (int errors = 0; errors < 16;) {
        int rc = A.receive_frame(d->ctx, d->frame);
        if (rc == AV_EAGAIN || rc == AV_EOF)
            return GST_FLOW_OK;
        if (rc < 0) {
            GstFlowReturn ret = decode_error(&self->parent, rc);
            if (ret != GST_FLOW_OK)
                return ret;
            errors++;
            continue;
        }
        GstFlowReturn ret = output(self);
        A.frame_unref(d->frame);
        if (ret != GST_FLOW_OK)
            return ret;
    }
    return GST_FLOW_OK;
}

static GstFlowReturn dec_handle_frame(GstVideoDecoder *dec, GstVideoCodecFrame *frame)
{
    CinderH265Dec *self = (CinderH265Dec *)dec;
    VDec *d = self->d;
    if (!d || (!d->ctx && !open_codec(d))) {
        G.release_frame(dec, frame);
        return GST_FLOW_NOT_NEGOTIATED;
    }
    GstMapInfo map;
    if (!G.buffer_map(frame->input_buffer, &map, GST_MAP_READ)) {
        G.release_frame(dec, frame);
        return GST_FLOW_ERROR;
    }
    /* libavcodec copies the data, and gives the pts back with the picture. */
    unsigned char *pkt = d->pkt;
    *(void **)(pkt + PKT_BUF) = NULL;
    *(int64_t *)(pkt + PKT_PTS) = frame->system_frame_number;
    *(int64_t *)(pkt + PKT_DTS) = AV_NOPTS;
    *(const unsigned char **)(pkt + PKT_DATA) = map.data;
    *(int *)(pkt + PKT_SIZE) = (int)map.size;
    GstFlowReturn ret = GST_FLOW_OK;
    int rc = AV_EAGAIN;
    for (int tries = 0; tries < 3 && rc == AV_EAGAIN && ret == GST_FLOW_OK; tries++) {
        rc = A.send_packet(d->ctx, pkt);
        if (rc == AV_EAGAIN)
            ret = receive(self);
    }
    *(const unsigned char **)(pkt + PKT_DATA) = NULL;
    *(int *)(pkt + PKT_SIZE) = 0;
    G.buffer_unmap(frame->input_buffer, &map);
    if (ret != GST_FLOW_OK) {
        G.codec_frame_unref(frame);
        return ret;
    }
    if (rc < 0) {
        /* No picture will come of it. */
        G.release_frame(dec, frame);
        ret = decode_error(dec, rc);
        return ret == GST_FLOW_OK ? receive(self) : ret;
    }
    G.codec_frame_unref(frame);
    return receive(self);
}

/* Sends out the pictures libavcodec holds back, and lets it take more. */
static GstFlowReturn dec_drain(GstVideoDecoder *dec)
{
    CinderH265Dec *self = (CinderH265Dec *)dec;
    VDec *d = self->d;
    if (!d || !d->ctx)
        return GST_FLOW_OK;
    GstFlowReturn ret = GST_FLOW_OK;
    if (A.send_packet(d->ctx, NULL) >= 0)
        ret = receive(self);
    A.flush(d->ctx);
    return ret;
}

static gboolean dec_flush(GstVideoDecoder *dec)
{
    VDec *d = ((CinderH265Dec *)dec)->d;
    if (d && d->ctx)
        A.flush(d->ctx);
    return TRUE;
}

static gboolean dec_start(GstVideoDecoder *dec)
{
    CinderH265Dec *self = (CinderH265Dec *)dec;
    free_dec(self->d);
    self->d = calloc(1, sizeof(VDec));
    if (!self->d)
        return FALSE;
    self->d->format = -1;
    return TRUE;
}

static gboolean dec_stop(GstVideoDecoder *dec)
{
    CinderH265Dec *self = (CinderH265Dec *)dec;
    free_dec(self->d);
    self->d = NULL;
    return TRUE;
}

static gboolean dec_set_format(GstVideoDecoder *dec, GstVideoCodecState *state)
{
    VDec *d = ((CinderH265Dec *)dec)->d;
    if (!d)
        return FALSE;
    if (d->input)
        G.state_unref(d->input);
    d->input = G.state_ref(state);
    /* The next picture sets the output again, from these caps. */
    forget_output(d);
    return d->ctx || open_codec(d);
}

static void dec_finalize(GObject *object)
{
    CinderH265Dec *self = (CinderH265Dec *)object;
    free_dec(self->d);
    self->d = NULL;
    parent_class->finalize(object);
}

static void dec_class_init(gpointer klass, gpointer data)
{
    (void)data;
    GObjectClass *object_class = klass;
    GstElementClass *element_class = klass;
    GstVideoDecoderClass *decoder_class = klass;
    parent_class = G.class_peek_parent(klass);
    object_class->finalize = dec_finalize;
    G.set_metadata(element_class, "H.265 video decoder", "Codec/Decoder/Video",
                   "Decodes H.265 with libavcodec, opened when GStreamer starts", "Cinder");
    G.add_template(element_class, &sink_template);
    G.add_template(element_class, &src_template);
    decoder_class->start = dec_start;
    decoder_class->stop = dec_stop;
    decoder_class->set_format = dec_set_format;
    decoder_class->handle_frame = dec_handle_frame;
    decoder_class->finish = dec_drain;
    decoder_class->drain = dec_drain;
    decoder_class->flush = dec_flush;
}

static void dec_init(GTypeInstance *instance, gpointer klass)
{
    (void)klass;
    CinderH265Dec *self = (CinderH265Dec *)instance;
    self->d = NULL;
    G.set_packetized(&self->parent, TRUE);
    G.vdefault_acceptcaps(&self->parent, TRUE);
    GST_PAD_SET_ACCEPT_TEMPLATE(GST_VIDEO_DECODER_SINK_PAD(self));
}

int h265_register_type(void)
{
    if (dec_type)
        return 1;
    GTypeInfo info;
    memset(&info, 0, sizeof info);
    info.class_size = sizeof(CinderH265DecClass);
    info.class_init = dec_class_init;
    info.instance_size = sizeof(CinderH265Dec);
    info.instance_init = dec_init;
    dec_type = G.type_register(G.vdec_type(), "CinderH265Dec", &info, 0);
    if (!dec_type)
        say("cannot register the CinderH265Dec type");
    return dec_type != 0;
}

/* Rank 128, what Phoenix gives the v4l2codecs plugin's elements anyway. */
gboolean h265_plugin_init(GstPlugin *plugin)
{
    return G.element_register(plugin, "v4l2slh265dec", GST_RANK_SECONDARY, dec_type);
}
