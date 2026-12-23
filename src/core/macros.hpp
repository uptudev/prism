#pragma once

#include <EABase/eabase.h>

#define NO_VEC static constexpr bool NO_VECTORIZE = true;
#define DO(...) EA_FORCE_INLINE static void update(__VA_ARGS__)
#define WITH(...) using Components = gen::List<__VA_ARGS__>;
#define FILTER(...) using Filter = gen::List<__VA_ARGS__>;
#define READS(...) using Reads = gen::List<__VA_ARGS__>;
#define WRITES(...) using Writes = gen::List<__VA_ARGS__>;
#define READS_EVENT(...) using ReadsEvents = gen::List<__VA_ARGS__>;
#define WRITES_EVENT(...) using WritesEvents = gen::List<__VA_ARGS__>;


#if defined(__clang__)
  #define LAMBDA_FORCE_INLINE __attribute__((always_inline))
  #define LOOP_IVDEP \
    _Pragma("clang loop vectorize(assume_safety) interleave(enable)")
#elif defined(_MSC_VER)
  #define LAMBDA_FORCE_INLINE [[msvc::forceinline]]
  #define LOOP_IVDEP __pragma(loop(ivdep))
#elif defined(__GNUC__)
  #define LAMBDA_FORCE_INLINE [[gnu::always_inline]]
  #define LOOP_IVDEP _Pragma("GCC ivdep")
#else
  #define LAMBDA_FORCE_INLINE
  #define LOOP_IVDEP
#endif

#if defined(__clang__) || defined(__GNUC__)
  #define NO_INLINE [[gnu::noinline]]
#elif defined(_MSC_VER)
  #define NO_INLINE __declspec(noinline)
#else
  #define NO_INLINE
#endif

#if defined(_MSC_VER)
  #define NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#elif defined(__has_cpp_attribute) && __has_cpp_attribute(no_unique_address)
  #define NO_UNIQUE_ADDRESS [[no_unique_address]]
#else
  #define NO_UNIQUE_ADDRESS
#endif
