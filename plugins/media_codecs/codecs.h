/*
 * What the media_codecs plugin's C files share: GStreamer, GObject, GLib
 * and libavcodec, all found with dlopen and dlsym, so the plugin's library
 * needs none of them to load.
 */

#ifndef CINDER_CODECS_H
#define CINDER_CODECS_H

#define G_DISABLE_CAST_CHECKS 1

#include <stddef.h>
#include <stdint.h>

#include <gst/audio/audio.h>
#include <gst/gst.h>
#include <gst/video/video.h>

/* Nothing declared here leaves the library: Phoenix's process has
 * libraries enough that a plain `G` or `say` could bind to another's. */
#pragma GCC visibility push(hidden)

typedef struct {
    const char *name;
    void **slot;
} Sym;

/* GStreamer, GObject and GLib. Only these pointers are called. */
struct gst_api {
    /* libgstreamer-1.0 */
    gboolean (*is_initialized)(void);
    GstElementFactory *(*factory_find)(const gchar *name);
    const gchar *(*feature_plugin_name)(GstPluginFeature *feature);
    void (*object_unref)(gpointer object);
    void (*mini_object_unref)(gpointer object);
    gboolean (*plugin_register_static)(gint major, gint minor, const gchar *name, const gchar *description,
                                       GstPluginInitFunc init, const gchar *version, const gchar *license,
                                       const gchar *source, const gchar *package, const gchar *origin);
    gboolean (*element_register)(GstPlugin *plugin, const gchar *name, guint rank, GType type);
    void (*set_metadata)(GstElementClass *klass, const gchar *longname, const gchar *classification,
                         const gchar *description, const gchar *author);
    void (*add_template)(GstElementClass *klass, GstStaticPadTemplate *templ);
    GstStructure *(*caps_structure)(const GstCaps *caps, guint index);
    gboolean (*structure_int)(const GstStructure *s, const gchar *field, gint *value);
    const gchar *(*structure_string)(const GstStructure *s, const gchar *field);
    const GValue *(*structure_value)(const GstStructure *s, const gchar *field);
    GType (*buffer_type)(void);
    gboolean (*buffer_map)(GstBuffer *buffer, GstMapInfo *info, GstMapFlags flags);
    void (*buffer_unmap)(GstBuffer *buffer, GstMapInfo *info);
    GQuark (*stream_error)(void);
    void (*message_full)(GstElement *element, GstMessageType type, GQuark domain, gint code, gchar *text,
                         gchar *debug, const gchar *file, const gchar *function, gint line);
    GstCaps *(*allowed_caps)(GstPad *pad);
    GstCaps *(*caps_from_string)(const gchar *text);
    gboolean (*caps_can_intersect)(const GstCaps *a, const GstCaps *b);

    /* libgstaudio-1.0 */
    GType (*adec_type)(void);
    gboolean (*set_output_format)(GstAudioDecoder *dec, const GstAudioInfo *info);
    GstFlowReturn (*afinish_frame)(GstAudioDecoder *dec, GstBuffer *buf, gint frames);
    GstBuffer *(*allocate_output)(GstAudioDecoder *dec, gsize size);
    void (*adefault_acceptcaps)(GstAudioDecoder *dec, gboolean use);
    GstFlowReturn (*adecoder_error)(GstAudioDecoder *dec, gint weight, GQuark domain, gint code, gchar *txt,
                                    gchar *debug, const gchar *file, const gchar *function, gint line);
    void (*info_init)(GstAudioInfo *info);
    void (*info_set_format)(GstAudioInfo *info, GstAudioFormat format, gint rate, gint channels,
                            const GstAudioChannelPosition *position);

    /* libgstvideo-1.0 */
    GType (*vdec_type)(void);
    GstVideoCodecState *(*set_output_state)(GstVideoDecoder *dec, GstVideoFormat fmt, guint width, guint height,
                                            GstVideoCodecState *reference);
    gboolean (*negotiate)(GstVideoDecoder *dec);
    GstFlowReturn (*allocate_output_frame)(GstVideoDecoder *dec, GstVideoCodecFrame *frame);
    GstFlowReturn (*vfinish_frame)(GstVideoDecoder *dec, GstVideoCodecFrame *frame);
    void (*release_frame)(GstVideoDecoder *dec, GstVideoCodecFrame *frame);
    GstVideoCodecFrame *(*get_frame)(GstVideoDecoder *dec, int frame_number);
    GList *(*get_frames)(GstVideoDecoder *dec);
    void (*set_packetized)(GstVideoDecoder *dec, gboolean packetized);
    void (*vdefault_acceptcaps)(GstVideoDecoder *dec, gboolean use);
    GstFlowReturn (*vdecoder_error)(GstVideoDecoder *dec, gint weight, GQuark domain, gint code, gchar *txt,
                                    gchar *debug, const gchar *file, const gchar *function, gint line);
    GstVideoCodecState *(*state_ref)(GstVideoCodecState *state);
    void (*state_unref)(GstVideoCodecState *state);
    void (*codec_frame_unref)(GstVideoCodecFrame *frame);
    gboolean (*frame_map)(GstVideoFrame *frame, const GstVideoInfo *info, GstBuffer *buffer, GstMapFlags flags);
    void (*frame_unmap)(GstVideoFrame *frame);

    /* libgobject-2.0 */
    GType (*type_register)(GType parent, const gchar *name, const GTypeInfo *info, GTypeFlags flags);
    gpointer (*class_peek_parent)(gpointer klass);
    gpointer (*value_boxed)(const GValue *value);

    /* libglib-2.0 */
    gchar *(*strdup)(const gchar *text);
    void (*list_free)(GList *list);
};
extern struct gst_api G;

/* GStreamer's core, GObject and GLib, which are loaded already. */
int load_gstreamer(void);
/* GStreamer's audio and video libraries, opened on first use. */
int load_gst_audio(void);
int load_gst_video(void);

/*
 * libavcodec. Only its public functions and the leading fields of
 * AVCodecParameters, AVPacket and AVFrame are used, which have stayed put
 * from libavcodec 58 (FFmpeg 4) on.
 */
#define AV_EAGAIN (-11)
#define AV_EOF (-0x20464F45) /* FFERRTAG('E', 'O', 'F', ' ') */
#define AV_PADDING 64
#define AV_NOPTS INT64_MIN

/* AVCodecParameters */
#define PAR_TYPE 0
#define PAR_ID 4
#define PAR_EXTRA 16
#define PAR_EXTRA_SIZE 24
/* AVPacket */
#define PKT_BUF 0
#define PKT_PTS 8
#define PKT_DTS 16
#define PKT_DATA 24
#define PKT_SIZE 32
/* AVFrame */
#define FRAME_DATA 0
#define FRAME_LINESIZE 64
#define FRAME_EXTENDED 96
#define FRAME_WIDTH 104
#define FRAME_HEIGHT 108
#define FRAME_SAMPLES 112
#define FRAME_FORMAT 116
/* After key_frame, pict_type and sample_aspect_ratio up to libavutil 59,
 * and after pict_type and sample_aspect_ratio from 60, aligned to 8 both
 * ways. */
#define FRAME_PTS 136

/* AVChannelLayout (libavutil 57.24 and later). */
struct av_layout {
    int order;
    int nb_channels;
    uint64_t mask;
    void *opaque;
};

struct av_api {
    unsigned (*version)(void);
    const void *(*by_name)(const char *name);
    const void *(*by_id)(int id);
    void *(*alloc_context)(const void *codec);
    void (*free_context)(void **ctx);
    void *(*par_alloc)(void);
    void (*par_free)(void **par);
    int (*par_to_context)(void *ctx, const void *par);
    int (*open)(void *ctx, const void *codec, void **options);
    void (*flush)(void *ctx);
    void *(*packet_alloc)(void);
    void (*packet_free)(void **pkt);
    int (*send_packet)(void *ctx, const void *pkt);
    int (*receive_frame)(void *ctx, void *frame);
    void *(*frame_alloc)(void);
    void (*frame_free)(void **frame);
    void (*frame_unref)(void *frame);
    void *(*mallocz)(size_t size);
    int (*opt_int)(void *obj, const char *name, int flags, int64_t *out);
    /* Since libavutil 57.24; without them, the older channel options. */
    int (*opt_layout)(void *obj, const char *name, int flags, struct av_layout *out);
    int (*layout_channel)(const struct av_layout *layout, unsigned index);
    void (*layout_uninit)(struct av_layout *layout);
    /* For video. */
    const char *(*pix_fmt_name)(int format);
    int (*dict_set)(void **dict, const char *key, const char *value, int flags);
    void (*dict_free)(void **dict);
};
extern struct av_api A;

/* Opens libavcodec once. av_name then says which, as
 * "libavcodec.so.61 (avcodec 61.19.100)". av_video is set when it has
 * what video decoding needs. */
int load_avcodec(void);
extern char av_name[64];
extern int av_video;

/* Sets the reason the last load or check failed, which `why` holds. */
void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
extern char why[256];

/* The AAC element: avdec_aac, in a plugin named "libav". */
int aac_load(const char *prefer);
int aac_register_type(void);
gboolean aac_plugin_init(GstPlugin *plugin);
extern char aac_backend_name[96];

/* The H.265 element: v4l2slh265dec, in a plugin named "v4l2codecs". */
int h265_load(void);
int h265_register_type(void);
gboolean h265_plugin_init(GstPlugin *plugin);

#pragma GCC visibility pop

#endif
