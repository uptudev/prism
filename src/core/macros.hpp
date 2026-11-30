#pragma once

#if defined(_MSC_VER)
  #define LAMBDA_FORCE_INLINE [[msvc::forceinline]]
  #define LOOP_IVDEP __pragma(loop(ivdep))
#elif defined(__clang__)
  #define LAMBDA_FORCE_INLINE [[gnu::always_inline]]
  #define LOOP_IVDEP _Pragma("clang loop vectorize(enable) interleave(enable)")
#elif defined(__GNUC__)
  #define LAMBDA_FORCE_INLINE [[gnu::always_inline]]
  #define LOOP_IVDEP _Pragma("GCC ivdep")
#else
  #define LAMBDA_FORCE_INLINE
  #define LOOP_IVDEP
#endif

#if defined(_MSC_VER)
  #define NO_INLINE __declspec(noinline)
#elif defined(__clang__) || defined(__GNUC__)
  #define NO_INLINE [[gnu::noinline]]
#else
  #define NO_INLINE
#endif
