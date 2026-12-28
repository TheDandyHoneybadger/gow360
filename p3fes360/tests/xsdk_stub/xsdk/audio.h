// What host/xenon/sound.cpp uses of xsdk's audio.h, answered by tests/sound.cpp.
#pragma once
#include <cstdint>
using NTSTATUS = std::int32_t;
#define NT_SUCCESS(s) ((s) >= 0)
constexpr NTSTATUS STATUS_IO_TIMEOUT = static_cast<NTSTATUS>(0xC00000B5u);
enum { XSDK_AUDIO_FRAME_SAMPLES = 256, XSDK_AUDIO_FRAME_FLOATS = 6 * 256 };
enum { XSDK_AUDIO_FRONT_LEFT, XSDK_AUDIO_FRONT_RIGHT };
NTSTATUS xsdk_audio_open(std::uint32_t);
NTSTATUS xsdk_audio_next_frame(std::uint32_t, float**);
void xsdk_audio_queue_frame();
NTSTATUS xsdk_audio_close();
