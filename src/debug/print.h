#ifndef DGE_SRC_DEBUG_PRINT_H_
#define DGE_SRC_DEBUG_PRINT_H_

#include <iostream>

namespace debug {
template <typename T>
inline void eprint(T t) {
  std::cerr << t;
}

inline void enewline() {
  std::cerr << std::endl;
}

template <typename T>
inline void eprintln(T t) {
  std::cerr << t << std::endl;
}
} // namespace debug

#endif  // DGE_SRC_DEBUG_PRINT_H_
