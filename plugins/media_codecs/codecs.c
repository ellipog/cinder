/*
 * The media_codecs plugin's GStreamer elements, for what Discord Phoenix
 * can't play with the GStreamer a Linux system has: AAC audio without
 * gst-libav (aac.c) and H.265 video without a hardware decoder (h265.c).
 * Both decode with the system's libavcodec, opened with dlopen when
 * GStreamer starts.
 *
 * This file opens GStreamer and libavcodec, registers the elements and
 * holds what plugin.calx calls: cinder_codecs_symbol, cinder_codecs_register
 * and cinder_codecs_message. Built with CINDER_CODECS_STANDALONE_AAC or
 * CINDER_CODECS_STANDALONE_H265, the files make an ordinary GStreamer
 * plugin with one of the elements instead, for gst-launch-1.0 and
 * gst-inspect-1.0.
 */

#define _GNU_SOURCE

#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codecs.h"

struct gst_api G;
struct av_api A;
char why[256];
char av_name[64];
int av_video;

void say(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    vsnprintf(why, sizeof why, format, ap);
    va_end(ap);
}

static int resolve(void *lib, const char *file, const Sym *syms, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        void *p = dlsym(lib, syms[i].name);
        if (!p) {
            say("%s has no %s", file, syms[i].name);
            return 0;
        }
        *syms[i].slot = p;
    }
    return 1;
}

#define SYM(field, name) {name, (void **)&G.field}

static const Sym gst_syms[] = {
    SYM(is_initialized, "gst_is_initialized"),
    SYM(factory_find, "gst_element_factory_find"),
    SYM(feature_plugin_name, "gst_plugin_feature_get_plugin_name"),
    SYM(object_unref, "gst_object_unref"),
    SYM(mini_object_unref, "gst_mini_object_unref"),
    SYM(plugin_register_static, "gst_plugin_register_static"),
    SYM(element_register, "gst_element_register"),
    SYM(set_metadata, "gst_element_class_set_static_metadata"),
    SYM(add_template, "gst_element_class_add_static_pad_template"),
    SYM(caps_structure, "gst_caps_get_structure"),
    SYM(structure_int, "gst_structure_get_int"),
    SYM(structure_string, "gst_structure_get_string"),
    SYM(structure_value, "gst_structure_get_value"),
    SYM(buffer_type, "gst_buffer_get_type"),
    SYM(buffer_map, "gst_buffer_map"),
    SYM(buffer_unmap, "gst_buffer_unmap"),
    SYM(stream_error, "gst_stream_error_quark"),
    SYM(message_full, "gst_element_message_full"),
    SYM(allowed_caps, "gst_pad_get_allowed_caps"),
    SYM(caps_from_string, "gst_caps_from_string"),
    SYM(caps_can_intersect, "gst_caps_can_intersect"),
};

static const Sym gobject_syms[] = {
    SYM(type_register, "g_type_register_static"),
    SYM(class_peek_parent, "g_type_class_peek_parent"),
    SYM(value_boxed, "g_value_get_boxed"),
};

static const Sym glib_syms[] = {
    SYM(strdup, "g_strdup"),
    SYM(list_free, "g_list_free"),
};

static const Sym audio_syms[] = {
    SYM(adec_type, "gst_audio_decoder_get_type"),
    SYM(set_output_format, "gst_audio_decoder_set_output_format"),
    SYM(afinish_frame, "gst_audio_decoder_finish_frame"),
    SYM(allocate_output, "gst_audio_decoder_allocate_output_buffer"),
    SYM(adefault_acceptcaps, "gst_audio_decoder_set_use_default_pad_acceptcaps"),
    SYM(adecoder_error, "_gst_audio_decoder_error"),
    SYM(info_init, "gst_audio_info_init"),
    SYM(info_set_format, "gst_audio_info_set_format"),
};

static const Sym video_syms[] = {
    SYM(vdec_type, "gst_video_decoder_get_type"),
    SYM(set_output_state, "gst_video_decoder_set_output_state"),
    SYM(negotiate, "gst_video_decoder_negotiate"),
    SYM(allocate_output_frame, "gst_video_decoder_allocate_output_frame"),
    SYM(vfinish_frame, "gst_video_decoder_finish_frame"),
    SYM(release_frame, "gst_video_decoder_release_frame"),
    SYM(get_frame, "gst_video_decoder_get_frame"),
    SYM(get_frames, "gst_video_decoder_get_frames"),
    SYM(set_packetized, "gst_video_decoder_set_packetized"),
    SYM(vdefault_acceptcaps, "gst_video_decoder_set_use_default_pad_acceptcaps"),
    SYM(vdecoder_error, "_gst_video_decoder_error"),
    SYM(state_ref, "gst_video_codec_state_ref"),
    SYM(state_unref, "gst_video_codec_state_unref"),
    SYM(codec_frame_unref, "gst_video_codec_frame_unref"),
    SYM(frame_map, "gst_video_frame_map"),
    SYM(frame_unmap, "gst_video_frame_unmap"),
};

#undef SYM

/* `loaded` libraries are open already (Phoenix or gst-launch-1.0 opened
 * them); the others are opened here. *state is set once it worked. */
static int load_libs(int *state, const char *file, int loaded, const Sym *syms, size_t n)
{
    if (*state > 0)
        return 1;
    void *lib = dlopen(file, RTLD_NOW | RTLD_LOCAL | (loaded ? RTLD_NOLOAD : 0));
    if (!lib) {
        if (loaded)
            say("%s isn't loaded", file);
        else
            say("cannot open %s (GStreamer's gst-plugins-base)", file);
        return 0;
    }
    if (!resolve(lib, file, syms, n))
        return 0;
    *state = 1;
    return 1;
}

int load_gstreamer(void)
{
    static int gst, gobject, glib;
    return load_libs(&gst, "libgstreamer-1.0.so.0", 1, gst_syms, sizeof gst_syms / sizeof gst_syms[0]) &&
           load_libs(&gobject, "libgobject-2.0.so.0", 1, gobject_syms, sizeof gobject_syms / sizeof gobject_syms[0]) &&
           load_libs(&glib, "libglib-2.0.so.0", 1, glib_syms, sizeof glib_syms / sizeof glib_syms[0]);
}

int load_gst_audio(void)
{
    static int audio;
    return load_libs(&audio, "libgstaudio-1.0.so.0", 0, audio_syms, sizeof audio_syms / sizeof audio_syms[0]);
}

int load_gst_video(void)
{
    static int video;
    return load_libs(&video, "libgstvideo-1.0.so.0", 0, video_syms, sizeof video_syms / sizeof video_syms[0]);
}

/* ------------------------------------------------------------------------
 * libavcodec.
 */

#define AV_OLDEST 58

#define ASYM(field, name) {name, (void **)&A.field}
static const Sym av_syms[] = {
    ASYM(version, "avcodec_version"),
    ASYM(by_name, "avcodec_find_decoder_by_name"),
    ASYM(by_id, "avcodec_find_decoder"),
    ASYM(alloc_context, "avcodec_alloc_context3"),
    ASYM(free_context, "avcodec_free_context"),
    ASYM(par_alloc, "avcodec_parameters_alloc"),
    ASYM(par_free, "avcodec_parameters_free"),
    ASYM(par_to_context, "avcodec_parameters_to_context"),
    ASYM(open, "avcodec_open2"),
    ASYM(flush, "avcodec_flush_buffers"),
    ASYM(packet_alloc, "av_packet_alloc"),
    ASYM(packet_free, "av_packet_free"),
    ASYM(send_packet, "avcodec_send_packet"),
    ASYM(receive_frame, "avcodec_receive_frame"),
    ASYM(frame_alloc, "av_frame_alloc"),
    ASYM(frame_free, "av_frame_free"),
    ASYM(frame_unref, "av_frame_unref"),
    ASYM(mallocz, "av_mallocz"),
    ASYM(opt_int, "av_opt_get_int"),
};
static const Sym av_layout_syms[] = {
    ASYM(opt_layout, "av_opt_get_chlayout"),
    ASYM(layout_channel, "av_channel_layout_channel_from_index"),
    ASYM(layout_uninit, "av_channel_layout_uninit"),
};
static const Sym av_video_syms[] = {
    ASYM(pix_fmt_name, "av_get_pix_fmt_name"),
    ASYM(dict_set, "av_dict_set"),
    ASYM(dict_free, "av_dict_free"),
};
#undef ASYM

int load_avcodec(void)
{
    static int state; /* 1 loaded, -1 failed with av_failed saying why */
    static char av_failed[sizeof why];
    if (state > 0)
        return 1;
    if (state < 0) {
        say("%s", av_failed);
        return 0;
    }
    char file[32];
    void *lib = NULL;
    for (int major = 70; major >= AV_OLDEST && !lib; major--) {
        snprintf(file, sizeof file, "libavcodec.so.%d", major);
        lib = dlopen(file, RTLD_NOW | RTLD_LOCAL);
    }
    if (!lib) {
        snprintf(file, sizeof file, "libavcodec.so");
        lib = dlopen(file, RTLD_NOW | RTLD_LOCAL);
    }
    if (!lib) {
        say("no libavcodec");
    } else if (resolve(lib, file, av_syms, sizeof av_syms / sizeof av_syms[0])) {
        if (!resolve(lib, file, av_layout_syms, sizeof av_layout_syms / sizeof av_layout_syms[0]))
            A.opt_layout = NULL;
        av_video = resolve(lib, file, av_video_syms, sizeof av_video_syms / sizeof av_video_syms[0]);
        unsigned v = A.version();
        if ((v >> 16) < AV_OLDEST) {
            say("%s is avcodec %u, older than %d", file, v >> 16, AV_OLDEST);
        } else {
            snprintf(av_name, sizeof av_name, "%s (avcodec %u.%u.%u)", file, v >> 16, (v >> 8) & 0xFF, v & 0xFF);
            state = 1;
            return 1;
        }
    }
    snprintf(av_failed, sizeof av_failed, "%s", why);
    state = -1;
    return 0;
}

/* ------------------------------------------------------------------------
 * What plugin.calx calls.
 */

/*
 * The address of `name` (len bytes, no NUL) among the exports of the ELF
 * library loaded at `base`, or 0. It reads the library's own symbol and
 * hash tables, so it's safe while the dynamic loader holds its lock.
 */
uint64_t cinder_codecs_symbol(uint64_t base, uint64_t name, uint64_t len)
{
    const char *want = (const char *)(uintptr_t)name;
    const ElfW(Ehdr) *eh = (const ElfW(Ehdr) *)(uintptr_t)base;
    if (!base || memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0)
        return 0;
    const ElfW(Phdr) *ph = (const ElfW(Phdr) *)(uintptr_t)(base + eh->e_phoff);
    const ElfW(Dyn) *dyn = NULL;
    for (int i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_DYNAMIC)
            dyn = (const ElfW(Dyn) *)(uintptr_t)(base + ph[i].p_vaddr);
    if (!dyn)
        return 0;
    uint64_t symtab = 0, strtab = 0, gnu_hash = 0, hash = 0;
    for (const ElfW(Dyn) *e = dyn; e->d_tag != DT_NULL; e++) {
        /* glibc rebases these in place; other loaders leave them as offsets. */
        uint64_t v = e->d_un.d_ptr < base ? e->d_un.d_ptr + base : e->d_un.d_ptr;
        switch (e->d_tag) {
        case DT_SYMTAB: symtab = v; break;
        case DT_STRTAB: strtab = v; break;
        case DT_GNU_HASH: gnu_hash = v; break;
        case DT_HASH: hash = v; break;
        default: break;
        }
    }
    if (!symtab || !strtab || (!gnu_hash && !hash))
        return 0;
    const ElfW(Sym) *syms = (const ElfW(Sym) *)(uintptr_t)symtab;
    const char *strs = (const char *)(uintptr_t)strtab;
#define MATCHES(s)                                                                                      \
    ((s)->st_shndx != SHN_UNDEF && (s)->st_value != 0 && strncmp(strs + (s)->st_name, want, len) == 0 && \
     strs[(s)->st_name + len] == 0)
    if (gnu_hash) {
        const uint32_t *h = (const uint32_t *)(uintptr_t)gnu_hash;
        uint32_t nbuckets = h[0], symoffset = h[1], bloom_size = h[2];
        const uint32_t *buckets = h + 4 + bloom_size * (sizeof(ElfW(Addr)) / 4);
        const uint32_t *chain = buckets + nbuckets;
        uint32_t want_hash = 5381;
        for (uint64_t i = 0; i < len; i++)
            want_hash = want_hash * 33 + (unsigned char)want[i];
        if (nbuckets == 0)
            return 0;
        uint32_t i = buckets[want_hash % nbuckets];
        if (i < symoffset)
            return 0;
        for (;; i++) {
            uint32_t got = chain[i - symoffset];
            if ((got | 1) == (want_hash | 1) && MATCHES(&syms[i]))
                return base + syms[i].st_value;
            if (got & 1)
                return 0;
        }
    }
    const uint32_t *h = (const uint32_t *)(uintptr_t)hash;
    uint32_t nbucket = h[0];
    const uint32_t *bucket = h + 2, *chain = bucket + nbucket;
    uint32_t want_hash = 0;
    for (uint64_t i = 0; i < len; i++) {
        want_hash = (want_hash << 4) + (unsigned char)want[i];
        uint32_t g = want_hash & 0xf0000000;
        if (g)
            want_hash ^= g >> 24;
        want_hash &= ~g;
    }
    if (nbucket == 0)
        return 0;
    for (uint32_t i = bucket[want_hash % nbucket]; i != STN_UNDEF; i = chain[i])
        if (MATCHES(&syms[i]))
            return base + syms[i].st_value;
#undef MATCHES
    return 0;
}

#define PLUGIN_ORIGIN "https://cinder.moe"
#define AAC_PLUGIN "libav"
#define AAC_DESCRIPTION "AAC audio decoding for Discord Phoenix, from Cinder"
#define H265_PLUGIN "v4l2codecs"
#define H265_DESCRIPTION "H.265 video decoding for Discord Phoenix, from Cinder"

/* What the last cinder_codecs_register has to say, a line per element. */
static char message[1024];

static void tell(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void tell(const char *format, ...)
{
    size_t at = strlen(message);
    if (at > 0 && at + 1 < sizeof message)
        message[at++] = '\n';
    va_list ap;
    va_start(ap, format);
    vsnprintf(message + at, sizeof message - at, format, ap);
    va_end(ap);
}

/* GStreamer keeps calling into this library once it has an element of it. */
static void stay_loaded(void)
{
    static int done;
    Dl_info me;
    if (!done && dladdr((void *)cinder_codecs_symbol, &me) && me.dli_fname)
        dlopen(me.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
    done = 1;
}

/* The element `name` GStreamer has, with its plugin's name in `plugin`. */
static int have_element(const char *name, char *plugin, size_t size)
{
    GstElementFactory *f = G.factory_find(name);
    if (!f)
        return 0;
    snprintf(plugin, size, "%s", G.feature_plugin_name((GstPluginFeature *)f));
    G.object_unref(f);
    return 1;
}

static int add_plugin(const char *plugin, const char *description, GstPluginInitFunc init, const char *element)
{
    char from[64];
    stay_loaded();
    if (!G.plugin_register_static(1, 0, plugin, description, init, "1.0", "MIT/X11", "cinder", "Cinder",
                                  PLUGIN_ORIGIN)) {
        tell("GStreamer refused the %s plugin", plugin);
        return 0;
    }
    if (!have_element(element, from, sizeof from) || strcmp(from, plugin) != 0) {
        tell("GStreamer has no %s from the %s plugin after registering it", element, plugin);
        return 0;
    }
    return 1;
}

static void register_aac(void)
{
    char plugin[64];
    if (have_element("avdec_aac", plugin, sizeof plugin))
        tell("GStreamer has avdec_aac from its %s plugin already", plugin);
    else if (!load_gst_audio() || !aac_load(NULL) || !aac_register_type())
        tell("no AAC decoder: %s", why);
    else if (add_plugin(AAC_PLUGIN, AAC_DESCRIPTION, aac_plugin_init, "avdec_aac"))
        tell("avdec_aac decodes AAC with %s", aac_backend_name);
}

/*
 * The H.265 decoders Phoenix takes (its table at 0x1974c3d0 in 2.0.101652),
 * but for vulkanh265dec: Phoenix only uses that one once a probe of its own
 * passes, and then ranks it above this element, so this one stays as the
 * fallback.
 */
static const char *const hardware_h265[] = {"v4l2slh265dec", "vah265dec", "nvh265dec", "nvh265sldec", "vaapih265dec"};

static void register_h265(void)
{
    char plugin[64];
    for (size_t i = 0; i < sizeof hardware_h265 / sizeof hardware_h265[0]; i++) {
        if (have_element(hardware_h265[i], plugin, sizeof plugin)) {
            tell("GStreamer decodes H.265 with %s from its %s plugin already", hardware_h265[i], plugin);
            return;
        }
    }
    if (!load_gst_video() || !h265_load() || !h265_register_type()) {
        tell("no H.265 decoder: %s", why);
    } else if (add_plugin(H265_PLUGIN, H265_DESCRIPTION, h265_plugin_init, "v4l2slh265dec")) {
        GstElementFactory *parser = G.factory_find("h265parse");
        tell("v4l2slh265dec decodes H.265 with %s%s", av_name,
             parser ? "" : ", but GStreamer has no h265parse (gst-plugins-bad), which Phoenix needs too");
        if (parser)
            G.object_unref(parser);
    }
}

#define NEWS 0
#define NOTHING_NEW 1

static pthread_mutex_t register_lock = PTHREAD_MUTEX_INITIALIZER;
static int registered;

/*
 * Registers the elements with the GStreamer that's running, once. Call it
 * after gst_init_check succeeded, never with the dynamic loader's lock
 * held: it opens libraries. Gives NEWS with cinder_codecs_message saying
 * what happened (including why an element didn't register), or NOTHING_NEW
 * when an earlier call did it all and there's nothing to say.
 */
int32_t cinder_codecs_register(void)
{
    pthread_mutex_lock(&register_lock);
    if (registered) {
        pthread_mutex_unlock(&register_lock);
        return NOTHING_NEW;
    }
    message[0] = 0;
    if (!load_gstreamer()) {
        tell("%s", why);
    } else if (!G.is_initialized()) {
        tell("GStreamer isn't initialized");
    } else {
        registered = 1;
        register_aac();
        register_h265();
    }
    pthread_mutex_unlock(&register_lock);
    return NEWS;
}

/* The message's lines, split by '\n'. */
uint64_t cinder_codecs_message(void)
{
    return (uint64_t)(uintptr_t)message;
}

uint64_t cinder_codecs_message_len(void)
{
    return strlen(message);
}

#if defined(CINDER_CODECS_STANDALONE_AAC) || defined(CINDER_CODECS_STANDALONE_H265)
/* As a plugin file. For AAC, CINDER_AAC_BACKEND=avcodec or fdk picks one
 * decoder. */
static gboolean standalone_init(GstPlugin *plugin)
{
#ifdef CINDER_CODECS_STANDALONE_AAC
    int ok = load_gstreamer() && load_gst_audio() && aac_load(getenv("CINDER_AAC_BACKEND")) && aac_register_type();
#else
    int ok = load_gstreamer() && load_gst_video() && h265_load() && h265_register_type();
#endif
    if (!ok) {
        fprintf(stderr, "cinder media_codecs: %s\n", why);
        return FALSE;
    }
#ifdef CINDER_CODECS_STANDALONE_AAC
    return aac_plugin_init(plugin);
#else
    return h265_plugin_init(plugin);
#endif
}

#ifdef CINDER_CODECS_STANDALONE_AAC
#define STANDALONE_NAME AAC_PLUGIN
#define STANDALONE_DESCRIPTION AAC_DESCRIPTION
#else
#define STANDALONE_NAME H265_PLUGIN
#define STANDALONE_DESCRIPTION H265_DESCRIPTION
#endif

GST_PLUGIN_EXPORT const GstPluginDesc gst_plugin_desc = {
    1, 0, STANDALONE_NAME, STANDALONE_DESCRIPTION, standalone_init, "1.0", "MIT/X11", "cinder", "Cinder",
    PLUGIN_ORIGIN, NULL, GST_PADDING_INIT,
};
#endif
