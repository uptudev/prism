module;
#include <iostream>

export module print;
export namespace debug {
template <typename T>
inline void eprint(const T& t) { std::cerr << t; }
inline void enewline() { std::cerr << std::endl; }
template <typename T>
inline void eprintln(const T& t) { 
  eprint(t); 
  enewline(); 
}
} // namespace debug
