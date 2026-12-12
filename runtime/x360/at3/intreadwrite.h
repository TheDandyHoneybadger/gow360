/* Endian-neutral replacement for at3_standalone's intreadwrite.h (Xbox 360 build).
 * The original maps AV_RL* to native loads and AV_RB* to byte-swapped native loads, which is
 * only right on a little-endian CPU. Here every access is assembled byte by byte, so the
 * ATRAC3/ATRAC3+ bit reader works on the big-endian Xenon too. tools/make_x360_project.py
 * copies this file over the fetched one. */
#pragma once
#include <stdint.h>
#include <string.h>

#include "compat.h"

#define AV_P8(p) ((const uint8_t *)(p))
#define AV_Q8(p) ((uint8_t *)(p))

#define AV_RB8(p) (AV_P8(p)[0])
#define AV_RL8(p) (AV_P8(p)[0])
#define AV_WB8(p, v) (AV_Q8(p)[0] = (uint8_t)(v))
#define AV_WL8(p, v) (AV_Q8(p)[0] = (uint8_t)(v))

#define AV_RB16(p) ((uint16_t)((AV_P8(p)[0] << 8) | AV_P8(p)[1]))
#define AV_RL16(p) ((uint16_t)((AV_P8(p)[1] << 8) | AV_P8(p)[0]))
#define AV_RB24(p) ((uint32_t)((AV_P8(p)[0] << 16) | (AV_P8(p)[1] << 8) | AV_P8(p)[2]))
#define AV_RL24(p) ((uint32_t)((AV_P8(p)[2] << 16) | (AV_P8(p)[1] << 8) | AV_P8(p)[0]))
#define AV_RB32(p) (((uint32_t)AV_P8(p)[0] << 24) | ((uint32_t)AV_P8(p)[1] << 16) | ((uint32_t)AV_P8(p)[2] << 8) | AV_P8(p)[3])
#define AV_RL32(p) (((uint32_t)AV_P8(p)[3] << 24) | ((uint32_t)AV_P8(p)[2] << 16) | ((uint32_t)AV_P8(p)[1] << 8) | AV_P8(p)[0])
#define AV_RB48(p) (((uint64_t)AV_RB16(p) << 32) | AV_RB32(AV_P8(p) + 2))
#define AV_RL48(p) (((uint64_t)AV_RL16(AV_P8(p) + 4) << 32) | AV_RL32(p))
#define AV_RB64(p) (((uint64_t)AV_RB32(p) << 32) | AV_RB32(AV_P8(p) + 4))
#define AV_RL64(p) (((uint64_t)AV_RL32(AV_P8(p) + 4) << 32) | AV_RL32(p))

#define AV_WB16(p, v) do { uint32_t v_ = (v); AV_Q8(p)[0] = (uint8_t)(v_ >> 8); AV_Q8(p)[1] = (uint8_t)v_; } while (0)
#define AV_WL16(p, v) do { uint32_t v_ = (v); AV_Q8(p)[1] = (uint8_t)(v_ >> 8); AV_Q8(p)[0] = (uint8_t)v_; } while (0)
#define AV_WB24(p, v) do { uint32_t v_ = (v); AV_Q8(p)[0] = (uint8_t)(v_ >> 16); AV_Q8(p)[1] = (uint8_t)(v_ >> 8); AV_Q8(p)[2] = (uint8_t)v_; } while (0)
#define AV_WL24(p, v) do { uint32_t v_ = (v); AV_Q8(p)[2] = (uint8_t)(v_ >> 16); AV_Q8(p)[1] = (uint8_t)(v_ >> 8); AV_Q8(p)[0] = (uint8_t)v_; } while (0)
#define AV_WB32(p, v) do { uint32_t v_ = (v); AV_Q8(p)[0] = (uint8_t)(v_ >> 24); AV_Q8(p)[1] = (uint8_t)(v_ >> 16); AV_Q8(p)[2] = (uint8_t)(v_ >> 8); AV_Q8(p)[3] = (uint8_t)v_; } while (0)
#define AV_WL32(p, v) do { uint32_t v_ = (v); AV_Q8(p)[3] = (uint8_t)(v_ >> 24); AV_Q8(p)[2] = (uint8_t)(v_ >> 16); AV_Q8(p)[1] = (uint8_t)(v_ >> 8); AV_Q8(p)[0] = (uint8_t)v_; } while (0)
#define AV_WB48(p, v) do { uint64_t w_ = (v); AV_WB16(p, (uint32_t)(w_ >> 32)); AV_WB32(AV_Q8(p) + 2, (uint32_t)w_); } while (0)
#define AV_WL48(p, v) do { uint64_t w_ = (v); AV_WL32(p, (uint32_t)w_); AV_WL16(AV_Q8(p) + 4, (uint32_t)(w_ >> 32)); } while (0)
#define AV_WB64(p, v) do { uint64_t w_ = (v); AV_WB32(p, (uint32_t)(w_ >> 32)); AV_WB32(AV_Q8(p) + 4, (uint32_t)w_); } while (0)
#define AV_WL64(p, v) do { uint64_t w_ = (v); AV_WL32(p, (uint32_t)w_); AV_WL32(AV_Q8(p) + 4, (uint32_t)(w_ >> 32)); } while (0)

/* native order (memory <-> register, no swap) */
static inline uint16_t av_rn16_(const void *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static inline uint32_t av_rn32_(const void *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint64_t av_rn64_(const void *p) { uint64_t v; memcpy(&v, p, 8); return v; }
#define AV_RN16(p) av_rn16_(p)
#define AV_RN32(p) av_rn32_(p)
#define AV_RN64(p) av_rn64_(p)
#define AV_WN16(p, v) do { uint16_t n_ = (uint16_t)(v); memcpy((p), &n_, 2); } while (0)
#define AV_WN32(p, v) do { uint32_t n_ = (uint32_t)(v); memcpy((p), &n_, 4); } while (0)
#define AV_WN64(p, v) do { uint64_t n_ = (uint64_t)(v); memcpy((p), &n_, 8); } while (0)
