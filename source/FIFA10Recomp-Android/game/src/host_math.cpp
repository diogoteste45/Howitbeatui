// The generated vector code calls roundevenf (round to nearest, ties to even), which the Windows CRT lacks.

#if defined(__x86_64__) || defined(_M_X64)
#include <smmintrin.h>

extern "C" __attribute__((target("sse4.1"))) float roundevenf(float x) {
  return _mm_cvtss_f32(
      _mm_round_ss(_mm_setzero_ps(), _mm_set_ss(x), _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC));
}
#endif
