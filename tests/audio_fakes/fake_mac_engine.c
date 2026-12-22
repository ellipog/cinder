/* Stands in for Discord's media engine on macOS in
 * tests/audio_tap_macos.calx: it imports the audio unit functions, as the
 * real one does. */
#include <AudioToolbox/AudioToolbox.h>

static AudioUnit unit;

/* Plays 0.5 on the left and -0.25 on the right. */
static OSStatus play(void *ctx, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *at, UInt32 bus, UInt32 frames,
                     AudioBufferList *list) {
    (void)flags, (void)at, (void)bus;
    if (ctx != &unit) return -1;
    for (UInt32 i = 0; i < frames; i++) {
        if (list->mNumberBuffers == 2) {
            ((float *)list->mBuffers[0].mData)[i] = 0.5f;
            ((float *)list->mBuffers[1].mData)[i] = -0.25f;
        } else {
            ((float *)list->mBuffers[0].mData)[2 * i] = 0.5f;
            ((float *)list->mBuffers[0].mData)[2 * i + 1] = -0.25f;
        }
    }
    return noErr;
}

/* Opens a unit that plays two float channels, together or apart, and
 * records one of 16-bit or float. */
void *engine_open(int32_t apart, int32_t mic_float) {
    AudioComponentInstanceNew((AudioComponent)&unit, &unit);
    AudioStreamBasicDescription out = {48000, kAudioFormatLinearPCM,
                                       kAudioFormatFlagIsFloat | (apart ? kAudioFormatFlagIsNonInterleaved : 0),
                                       apart ? 4 : 8, 1, apart ? 4 : 8, 2, 32, 0};
    AudioStreamBasicDescription in = {44100, kAudioFormatLinearPCM,
                                      mic_float ? kAudioFormatFlagIsFloat : kAudioFormatFlagIsSignedInteger,
                                      mic_float ? 4 : 2, 1, mic_float ? 4 : 2, 1, mic_float ? 32 : 16, 0};
    AURenderCallbackStruct cb = {play, &unit};
    AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &out, sizeof out);
    AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, &in, sizeof in);
    AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    AudioUnitInitialize(unit);
    return unit;
}

/* Reads the microphone: `bytes` into `data`. */
int32_t engine_record(void *data, uint32_t bytes) {
    AudioBufferList list = {1, {{1, bytes, data}}};
    AudioUnitRenderActionFlags flags = 0;
    AudioTimeStamp at = {0};
    return AudioUnitRender(unit, &flags, &at, 1, 4, &list);
}

void engine_close(void) { AudioComponentInstanceDispose(unit); }
