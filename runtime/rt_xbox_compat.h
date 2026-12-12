/* Xbox 360 (XDK, MSVC 2010-era compiler) compatibility shims.
 * Included first by psp_rt.h when _XBOX is defined. */
#pragma once
#if defined(_XBOX)

#include <xtl.h>
#include <ppcintrinsics.h>
#include <float.h>

/* C mode in this compiler has no `inline`; C++ mode does. */
#if !defined(__cplusplus)
#define inline __inline
#endif

/* stdint.h exists from VS2010 on; older XDK toolsets need these. */
#if defined(_MSC_VER) && _MSC_VER < 1600
typedef signed __int8 int8_t;   typedef unsigned __int8 uint8_t;
typedef signed __int16 int16_t; typedef unsigned __int16 uint16_t;
typedef signed __int32 int32_t; typedef unsigned __int32 uint32_t;
typedef signed __int64 int64_t; typedef unsigned __int64 uint64_t;
#endif

/* C99 classification macros missing from this math.h. */
#ifndef isnan
#define isnan(x) _isnan((double)(x))
#endif
#ifndef isinf
#define isinf(x) (!_finite((double)(x)) && !_isnan((double)(x)))
#endif

#endif /* _XBOX */
