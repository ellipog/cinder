/* Stands in for CoreAudio's audio units in tests/audio_tap_macos.calx: it
 * keeps the callback and formats a unit is given, and the test plays the
 * sound server's part. */
#include <AudioToolbox/AudioToolbox.h>
#include <stdlib.h>
#include <string.h>

struct fake {
    AURenderCallbackStruct render;
    AudioStreamBasicDescription format[2];
};

OSStatus AudioComponentInstanceNew(AudioComponent c, AudioComponentInstance *out) {
    (void)c;
    *out = calloc(1, sizeof(struct fake));
    return noErr;
}
OSStatus AudioComponentInstanceDispose(AudioComponentInstance unit) {
    free(unit);
    return noErr;
}
OSStatus AudioUnitInitialize(AudioUnit unit) {
    (void)unit;
    return noErr;
}
OSStatus AudioUnitSetProperty(AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement bus,
                              const void *data, UInt32 size) {
    (void)scope;
    struct fake *f = (struct fake *)unit;
    if (id == kAudioUnitProperty_SetRenderCallback) memcpy(&f->render, data, size);
    if (id == kAudioUnitProperty_StreamFormat) memcpy(&f->format[bus], data, size);
    return noErr;
}
/* The microphone: 0.25 in every sample. */
OSStatus AudioUnitRender(AudioUnit unit, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *at, UInt32 bus,
                         UInt32 frames, AudioBufferList *list) {
    (void)flags, (void)at, (void)frames;
    struct fake *f = (struct fake *)unit;
    for (UInt32 b = 0; b < list->mNumberBuffers; b++) {
        AudioBuffer *buf = &list->mBuffers[b];
        if (f->format[bus].mBitsPerChannel == 16)
            for (UInt32 i = 0; i < buf->mDataByteSize / 2; i++) ((SInt16 *)buf->mData)[i] = 8192;
        else
            for (UInt32 i = 0; i < buf->mDataByteSize / 4; i++) ((float *)buf->mData)[i] = 0.25f;
    }
    return noErr;
}

/* Asks the unit for 4 frames to play. Two channels, together or apart. */
int32_t fake_pull(AudioUnit unit, float *out, int32_t apart) {
    struct fake *f = (struct fake *)unit;
    struct {
        UInt32 n;
        AudioBuffer b[2];
    } list = {apart ? 2 : 1, {{apart ? 1 : 2, apart ? 16 : 32, out}, {1, 16, out + 4}}};
    AudioUnitRenderActionFlags flags = 0;
    AudioTimeStamp at = {0};
    return f->render.inputProc(f->render.inputProcRefCon, &flags, &at, 0, 4, (AudioBufferList *)&list);
}
