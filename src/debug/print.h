#ifndef DGE_SRC_DEBUG_PRINT_H_
#define DGE_SRC_DEBUG_PRINT_H_

#include <iostream>

namespace debug {
template <typename T>
inline void EPrint(T t) {
  std::cerr << t;
}

inline void ENewLine() {
  std::cerr << std::endl;
}

template <typename T>
inline void EPrintLn(T t) {
  std::cerr << t << std::endl;
}
} // namespace debug

#endif  // DGE_SRC_DEBUG_PRINT_H_
