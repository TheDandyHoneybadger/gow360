/* Xbox 360 audio device: included by rt_audio.c in place of the SDL3 stream when _XBOX is defined.
 * The mix (44100 Hz, stereo, host-endian int16 = big-endian on the 360, which is what XAudio2
 * wants there) is cut into fixed chunks and queued on one source voice. Same latency target and
 * drift control as the SDL path: the queue is kept near 50 ms by nudging the frequency ratio. */
#include <xtl.h>
#include <xaudio2.h>

#define TARGET_FRAMES 2205u   /* 50 ms */
#define LOW_FRAMES 441u       /* 10 ms */
#define CHUNK_FRAMES 512u
#define NCHUNKS 32u           /* 370 ms of buffers in flight at most */

static IXAudio2 *g_xa;
static IXAudio2MasteringVoice *g_master;
static IXAudio2SourceVoice *g_src;
static int16_t g_chunks[NCHUNKS][CHUNK_FRAMES * 2];
static uint32_t g_chunk_ix, g_chunk_fill;
static double g_level = TARGET_FRAMES, g_ratio = 1.0;
static uint64_t g_ratio_t, g_underruns;
static int g_primed;
static double g_underrun_at[8];

static uint64_t xa_ms(void) { return (uint64_t)GetTickCount(); }

static uint32_t queued_frames(void) {
    XAUDIO2_VOICE_STATE s;
    g_src->GetState(&s);
    return s.BuffersQueued * CHUNK_FRAMES + g_chunk_fill;
}

static void submit_chunk(void) {
    XAUDIO2_VOICE_STATE s;
    g_src->GetState(&s);
    if (s.BuffersQueued >= NCHUNKS - 1) { g_chunk_fill = 0; return; }  /* never overwrite a queued chunk: drop */
    XAUDIO2_BUFFER b;
    memset(&b, 0, sizeof(b));
    b.AudioBytes = g_chunk_fill * 4;
    b.pAudioData = (const BYTE *)g_chunks[g_chunk_ix];
    g_src->SubmitSourceBuffer(&b);
    g_chunk_ix = (g_chunk_ix + 1) % NCHUNKS;
    g_chunk_fill = 0;
}

static int sdl_open(void) {
    if (FAILED(XAudio2Create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR))) { fprintf(stderr, "[audio] XAudio2Create failed\n"); return 0; }
    if (FAILED(g_xa->CreateMasteringVoice(&g_master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, 0, NULL))) {
        fprintf(stderr, "[audio] CreateMasteringVoice failed\n");
        return 0;
    }
    WAVEFORMATEX wf;
    memset(&wf, 0, sizeof(wf));
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = 2;
    wf.nSamplesPerSec = 44100;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = 44100 * 4;
    if (FAILED(g_xa->CreateSourceVoice(&g_src, &wf, 0, 1.02f, NULL, NULL, NULL))) {
        fprintf(stderr, "[audio] CreateSourceVoice failed\n");
        return 0;
    }
    g_src->Start(0, XAUDIO2_COMMIT_NOW);
    printf("[audio] XAudio2, 44100 Hz stereo, %u ms latency\n", TARGET_FRAMES * 1000 / 44100);
    return 1;
}

static void sdl_put(const int16_t *s, uint32_t frames) {
    if (!g_src) return;
    while (frames) {
        uint32_t n = CHUNK_FRAMES - g_chunk_fill;
        if (n > frames) n = frames;
        memcpy(g_chunks[g_chunk_ix] + g_chunk_fill * 2, s, (size_t)n * 4);
        g_chunk_fill += n;
        s += n * 2;
        frames -= n;
        if (g_chunk_fill == CHUNK_FRAMES) submit_chunk();
    }
}

static void sdl_silence(uint32_t frames) {
    static const int16_t zero[1024 * 2] = { 0 };
    while (frames) {
        uint32_t n = frames > 1024 ? 1024 : frames;
        sdl_put(zero, n);
        frames -= n;
    }
}

void rt_audio_host_sync(void) {
    if (!g_src) return;
    uint32_t queued = queued_frames();
    if (queued < LOW_FRAMES) {
        sdl_silence(TARGET_FRAMES - queued);
        if (g_chunk_fill) submit_chunk();
        if (g_primed && g_nonzero) {
            if (g_underruns < 8) g_underrun_at[g_underruns] = (double)g_flushed / 44100;
            g_underruns++;
        }
        g_primed = 1;
        g_level = TARGET_FRAMES;
        return;
    }
    g_primed = 1;
    g_level += (queued - g_level) * 0.02;
    uint64_t t = xa_ms();
    if (t - g_ratio_t >= 200) {
        g_ratio_t = t;
        double r = 1.0 + 0.01 * (g_level - TARGET_FRAMES) / TARGET_FRAMES;
        r = r < 0.995 ? 0.995 : r > 1.005 ? 1.005 : r;
        if (r != g_ratio) { g_ratio = r; g_src->SetFrequencyRatio((float)r, XAUDIO2_COMMIT_NOW); }
    }
}

void rt_audio_pause(int on) {
    if (!g_src) return;
    if (on) g_src->Stop(0, XAUDIO2_COMMIT_NOW);
    else g_src->Start(0, XAUDIO2_COMMIT_NOW);
}

static void sdl_close(void) {
    if (g_src) { g_src->Stop(0, XAUDIO2_COMMIT_NOW); g_src->DestroyVoice(); g_src = NULL; }
    if (g_master) { g_master->DestroyVoice(); g_master = NULL; }
    if (g_xa) { g_xa->Release(); g_xa = NULL; }
}
